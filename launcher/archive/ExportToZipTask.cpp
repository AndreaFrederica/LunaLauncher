// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2025 Trial97 <alexandru.tripon97@gmail.com>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "ExportToZipTask.h"

#include <QtConcurrent>

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <utility>

namespace MMCZip {
namespace {
// Only for instance/pack exports, never world backups or arbitrary ZIP jobs.
Result<QByteArray> portableSettings(const QString& path, bool ini)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(file.errorString());
    const auto data = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return std::unexpected(file.errorString());
    if (ini) {
        // Keep unrelated groups, escaping and comments byte-for-byte.
        QByteArray filtered;
        bool general = true;
        for (qsizetype pos = 0; pos < data.size();) {
            const auto newline = data.indexOf('\n', pos);
            const auto end = newline < 0 ? data.size() : newline + 1;
            const auto line = data.sliced(pos, end - pos);
            pos = end;
            auto text = line.trimmed();
            if (text.startsWith("\xef\xbb\xbf"))
                text.remove(0, 3);
            if (text.startsWith('['))
                general = text.compare("[General]", Qt::CaseInsensitive) == 0;
            const auto key = text.left(text.indexOf('=')).trimmed();
            if (general && (key == "uuid" || key == "shortcuts"))
                continue;
            filtered += line;
        }
        return filtered;
    }
    const auto document = QJsonDocument::fromJson(data);
    if (!document.isObject())
        return std::unexpected(QObject::tr("Invalid Luna settings: %1").arg(path));
    auto root = document.object();
    auto settings = root.value("settings").toObject();
    if (!settings.contains("uuid") && !settings.contains("shortcuts"))
        return data;
    settings.remove("uuid");
    settings.remove("shortcuts");
    root.insert("settings", settings);
    return QJsonDocument(root).toJson();
}
}  // namespace

ExportToZipTask::~ExportToZipTask()
{
    abort();
    m_buildZipFuture.waitForFinished();
}

void ExportToZipTask::executeTask()
{
    m_phase.store(Phase::Running);
    setStatus(tr("Adding files..."));
    setProgress(0, m_files.size());
    m_buildZipFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this] {
        auto result = exportZip();
        finishIO();
        return result;
    });
    connect(&m_buildZipWatcher, &QFutureWatcher<Result<>>::finished, this, &ExportToZipTask::finish, Qt::UniqueConnection);
    m_buildZipWatcher.setFuture(m_buildZipFuture);
}

Result<> ExportToZipTask::exportZip()
{
    if (!m_dir.exists())
        return std::unexpected(tr("Folder does not exist: %1").arg(m_dir.absolutePath()));
    if (cancelled())
        return {};
    TRY(m_output.open());
    const auto write = [this]() -> Result<> {
        for (auto it = m_extraFiles.cbegin(); it != m_extraFiles.cend(); ++it) {
            if (cancelled())
                return {};
            TRY(m_output.addFile(it.key(), it.value()));
        }
        qsizetype completed = 0;
        for (const QFileInfo& file : std::as_const(m_files)) {
            if (cancelled())
                return {};
            auto absolute = file.absoluteFilePath();
            const auto relative = m_dir.relativeFilePath(absolute);
            ++completed;
            QMetaObject::invokeMethod(this, [this, relative, completed] {
                if (!isRunning())
                    return;
                setStatus(tr("Compressing: %1").arg(relative));
                setProgress(completed, m_files.size());
            }, Qt::QueuedConnection);
            if (m_followSymlinks)
                absolute = file.isSymLink() ? file.symLinkTarget() : file.canonicalFilePath();
            if (!m_excludeFiles.contains(relative)) {
                const bool instanceConfig = relative.compare("instance.cfg", Qt::CaseInsensitive) == 0;
                if (m_omitInstanceIdentity && (instanceConfig || file.fileName().compare("luna.settings.json", Qt::CaseInsensitive) == 0)) {
                    TRY_INTO(const auto& data, portableSettings(absolute, instanceConfig))
                    TRY(m_output.addFile(m_destinationPrefix + relative, data))
                    continue;
                }
                if (const auto result = m_output.addFile(absolute, m_destinationPrefix + relative); !result)
                    return std::unexpected(tr("Could not compress %1: %2").arg(relative, result.error()));
            }
        }
        return {};
    };
    const auto written = write();
    const auto closed = m_output.close();
    finishIO();
    if (!written || !closed || cancelled())
        QFile::remove(m_outputPath);
    return written ? closed : written;
}

void ExportToZipTask::finish()
{
    if (cancelled())
        emitAborted();
    else if (const auto result = m_buildZipFuture.result(); !result)
        emitFailed(result.error());
    else
        emitSucceeded();
}

bool ExportToZipTask::abort()
{
    // The worker owns cleanup. Refuse a late abort once the output is committed.
    auto expected = Phase::Running;
    return m_phase.compare_exchange_strong(expected, Phase::Cancelled) || expected == Phase::Cancelled;
}
}  // namespace MMCZip
