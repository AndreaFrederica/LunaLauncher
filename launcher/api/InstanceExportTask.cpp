// SPDX-License-Identifier: GPL-3.0-only

#include "InstanceExportTask.h"
#include "ExportSelection.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include "BaseInstance.h"
#include "MMCZip.h"
#include "archive/ExportToZipTask.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "modplatform/flame/FlamePackExportTask.h"
#include "modplatform/modrinth/ModrinthPackExportTask.h"

InstanceExportTask::InstanceExportTask(BaseInstance* instance, QJsonObject parameters)
    : m_instance(instance), m_parameters(std::move(parameters))
{
    setStatus(tr("正在准备导出实例"));
}

void InstanceExportTask::executeTask()
{
    if (!m_instance) {
        fail(tr("Instance not found."));
        return;
    }
    if (m_instance->isRunning()) {
        fail(tr("An instance cannot be exported while it is running."));
        return;
    }
    const auto outputPath = m_parameters.value("output").toString().trimmed();
    const auto format = m_parameters.value("format").toString("zip").trimmed().toLower();
    if (outputPath.isEmpty()) {
        fail(tr("An output path is required."));
        return;
    }
    if (format != "zip" && format != "modrinth" && format != "curseforge") {
        fail("format must be zip, modrinth, or curseforge.");
        return;
    }
    const QFileInfo outputInfo(outputPath);
    if (outputInfo.exists() && !m_parameters.value("overwrite").toBool(false)) {
        fail(tr("The output file already exists. Set overwrite=true to replace it."));
        return;
    }
    const auto parent = outputInfo.absoluteDir();
    if (!parent.exists() && !QDir().mkpath(parent.absolutePath())) {
        fail(tr("Could not create the output directory."));
        return;
    }
    const auto root = QDir(m_instance->instanceRoot());
    const auto outputRelative = root.relativeFilePath(outputInfo.absoluteFilePath());
    if (!outputRelative.startsWith("../") && !QDir::isAbsolutePath(outputRelative)) {
        fail("Export output must be outside the instance directory.");
        return;
    }

    m_staging = std::make_unique<QTemporaryDir>(parent.filePath(".neo-export-XXXXXX"));
    if (!m_staging->isValid()) {
        fail("Could not stage export.");
        return;
    }
    m_stagedOutput = m_staging->filePath("pack.zip");
    m_output = outputPath;

    const auto excluded = ExportSelection::filter(m_instance->instanceRoot(), m_instance->gameRoot(), m_parameters);
    const auto modMode = m_parameters.value("modMode").toString("auto");
    if (modMode != "auto" && modMode != "bundled" && modMode != "links") {
        fail("modMode must be auto, bundled, or links.");
        return;
    }

    QFileInfoList files;
    if (format == "zip") {
        if (!MMCZip::collectFileListRecursively(m_instance->instanceRoot(), nullptr, &files, excluded)) {
            fail(tr("Unable to enumerate instance files."));
            return;
        }
        m_fileCount = files.size();
        auto zipTask = makeShared<MMCZip::ExportToZipTask>(m_stagedOutput, m_instance->instanceRoot(), files, "", true);
        zipTask->omitInstanceIdentity();
        m_child = zipTask;
    } else {
        auto mc = dynamic_cast<MinecraftInstance*>(m_instance);
        if (!mc) {
            fail("Pack export requires a Minecraft instance.");
            return;
        }
        const auto profile = mc->getPackProfile();
        if (const auto result = profile->ensureLoaded(); !result) {
            fail(result.error);
            return;
        }
        if (profile->getComponentVersion("net.minecraft").isEmpty()) {
            fail(tr("The instance has no Minecraft version to export."));
            return;
        }
        const auto name = m_parameters.value("name").toString(m_instance->name());
        const auto version = m_parameters.value("version").toString();
        if (version.isEmpty()) {
            fail("Pack version is required.");
            return;
        }
        if (format == "modrinth") {
            m_child = makeShared<ModrinthPackExportTask>(name, version, m_parameters.value("summary").toString(),
                                                               m_parameters.value("optionalFiles").toBool(), m_instance, m_stagedOutput, excluded, modMode);
        } else {
            FlamePackExportOptions options{ name, version, m_parameters.value("author").toString(),
                m_parameters.value("optionalFiles").toBool(), MinecraftInstancePtr(mc, [](MinecraftInstance*) {}), m_stagedOutput,
                excluded, m_parameters.value("recommendedRAM").toInt(), modMode };
            m_child = Task::Ptr(new FlamePackExportTask(std::move(options)));
        }
    }
    if (!m_child) {
        fail(tr("The export task could not be created."));
        return;
    }
    connect(m_child.get(), &Task::status, this, &Task::setStatus);
    connect(m_child.get(), &Task::progress, this, &Task::setProgress);
    connect(m_child.get(), &Task::finished, this, [this] {
        if (m_aborted) {
            m_staging.reset();
            return;
        }
        if (!m_child->wasSuccessful()) {
            fail(m_child->failReason().isEmpty() ? tr("Export failed.") : m_child->failReason());
            return;
        }
        publish();
    });
    m_child->start();
}

void InstanceExportTask::publish()
{
    setStatus(tr("正在写入导出文件"));
    QFile source(m_stagedOutput);
    QSaveFile destination(m_output);
    if (!source.open(QIODevice::ReadOnly) || !destination.open(QIODevice::WriteOnly)) {
        source.close();
        fail(tr("Could not publish export."));
        return;
    }
    while (!source.atEnd()) {
        const auto bytes = source.read(1024 * 1024);
        if (bytes.isEmpty() || destination.write(bytes) != bytes.size()) {
            source.close();
            fail(tr("Export write failed."));
            return;
        }
    }
    source.close();
    if (!destination.commit()) {
        fail(destination.errorString());
        return;
    }
    m_staging.reset();
    setStatus(tr("导出完成"));
    emitSucceeded();
}

void InstanceExportTask::fail(const QString& message)
{
    m_staging.reset();
    if (!m_aborted) emitFailed(message);
}

QList<Task*> InstanceExportTask::getSubTasks() const
{
    return m_child ? QList<Task*>{ m_child.get() } : QList<Task*>{};
}

bool InstanceExportTask::abort()
{
    m_aborted = true;
    if (m_child) m_child->abort();
    emitAborted();
    return true;
}
