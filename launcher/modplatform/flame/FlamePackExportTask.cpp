// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include "FlamePackExportTask.h"
#include <QJsonArray>
#include <QJsonObject>

#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QtConcurrentRun>
#include <algorithm>
#include <iterator>
#include <memory>
#include "Application.h"
#include "FileOperationPool.h"
#include "FileSystem.h"
#include "Json.h"
#include "minecraft/PackProfile.h"
#include "minecraft/mod/ModFolderModel.h"
#include "modplatform/ModIndex.h"
#include "modplatform/flame/FlameModIndex.h"
#include "modplatform/helpers/HashUtils.h"
#include "tasks/Task.h"
#include "tasks/ConcurrentTask.h"

#include "archive/ExportToZipTask.h"

const QString FlamePackExportTask::TEMPLATE = "<li><a href=\"{url}\">{name}{authors}</a></li>\n";
const QStringList FlamePackExportTask::FILE_EXTENSIONS({ "jar", "zip", "litemod", "nilmod" });

static QString availableSha1(const QJsonObject& file)
{
    if (!file["isAvailable"].toBool()) return {};
    for (const auto& hash : file["hashes"].toArray()) {
        const auto entry = hash.toObject();
        if (entry["algo"].toInt() == 1) return entry["value"].toString();
    }
    return {};
}

FlamePackExportTask::FlamePackExportTask(FlamePackExportOptions&& options)
    : m_options(std::move(options)), m_gameRoot(m_options.instance->gameRoot())
{}

void FlamePackExportTask::executeTask()
{
    setStatus(tr("Searching for files..."));
    setProgress(0, 5);
    collectFiles();
}

bool FlamePackExportTask::abort()
{
    if (task) {
        task->abort();
        return true;
    }
    return false;
}

void FlamePackExportTask::collectFiles()
{
    setAbortable(false);
    QCoreApplication::processEvents();

    files.clear();
    if (!MMCZip::collectFileListRecursively(m_options.instance->gameRoot(), nullptr, &files, m_options.filter)) {
        emitFailed(tr("Could not search for files"));
        return;
    }
    collectLunaUiFiles();

    pendingHashes.clear();
    knownFiles.clear();
    resolvedFiles.clear();

    m_options.instance->loaderModList()->update();
    connect(m_options.instance->loaderModList().get(), &ModFolderModel::updateFinished, this, &FlamePackExportTask::collectHashes);
}

void FlamePackExportTask::collectLunaUiFiles()
{
    rootExtraFiles.clear();

    const QString lunaUiRootPath = FS::PathCombine(m_options.instance->instanceRoot(), "lunaui");
    QDir lunaUiRoot(lunaUiRootPath);
    if (!lunaUiRoot.exists()) {
        return;
    }

    QDirIterator it(lunaUiRootPath, QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo fileInfo = it.fileInfo();
        if (m_options.filter && m_options.filter(fileInfo)) {
            continue;
        }

        const QString relative = lunaUiRoot.relativeFilePath(fileInfo.absoluteFilePath());
        if (relative == ".." || relative.startsWith("../")) {
            qWarning() << "Skipping lunaui file outside root:" << fileInfo.absoluteFilePath();
            continue;
        }

        rootExtraFiles.append({ fileInfo.absoluteFilePath(), QString("lunaui/%1").arg(relative) });
    }
}

void FlamePackExportTask::collectHashes()
{
    setAbortable(true);
    setStatus(tr("Finding file hashes..."));
    setProgress(1, 5);
    auto allMods = m_options.instance->loaderModList()->allMods();
    ConcurrentTask::Ptr hashingTask(new ConcurrentTask("MakeHashesTask", APPLICATION->settings()->get("NumberOfConcurrentTasks").toInt()));
    task.reset(hashingTask);
    for (const QFileInfo& file : files) {
        const QString relative = m_gameRoot.relativeFilePath(file.absoluteFilePath());
        if (m_options.modMode == "bundled" && (relative.startsWith("mods/") || relative.startsWith("coremods/") || relative.startsWith("nilmods/"))) continue;
        // require sensible file types
        if (!std::any_of(FILE_EXTENSIONS.begin(), FILE_EXTENSIONS.end(), [&relative](const QString& extension) {
                return relative.endsWith('.' + extension) || relative.endsWith('.' + extension + ".disabled");
            }))
            continue;

        if (relative.startsWith("resourcepacks/") &&
            (relative.endsWith(".zip") || relative.endsWith(".zip.disabled"))) {  // is resourcepack
            auto hashTask = Hashing::createHasher(file.absoluteFilePath(), ModPlatform::ResourceProvider::FLAME);
            connect(hashTask.get(), &Hashing::Hasher::resultsReady, [this, relative, file](QString hash) {
                if (m_state == Task::State::Running) {
                    pendingHashes.insert(hash, { relative, file.absoluteFilePath(), relative.endsWith(".zip"), false });
                }
            });
            connect(hashTask.get(), &Task::failed, this, &FlamePackExportTask::emitFailed);
            hashingTask->addTask(hashTask);
            continue;
        }

        if (auto modIter = std::find_if(allMods.begin(), allMods.end(), [&file](Mod* mod) { return mod->fileinfo() == file; });
            modIter != allMods.end()) {
            const Mod* mod = *modIter;
            if (!mod || mod->type() == ResourceType::FOLDER) {
                continue;
            }
            const auto metadata = mod->metadata();
            if (metadata && metadata->provider == ModPlatform::ResourceProvider::FLAME) {
                const auto addonId = metadata->project_id.toInt();
                const auto fileId = metadata->file_id.toInt();
                if (addonId > 0 && fileId > 0)
                    knownFiles.insert(fileId, { mod->name(), mod->fileinfo().absoluteFilePath(), mod->enabled(), true, addonId });
            }
            auto hashTask = Hashing::createHasher(mod->fileinfo().absoluteFilePath(), ModPlatform::ResourceProvider::FLAME);
            connect(hashTask.get(), &Hashing::Hasher::resultsReady, [this, mod](QString hash) {
                if (m_state == Task::State::Running) {
                    pendingHashes.insert(hash, { mod->name(), mod->fileinfo().absoluteFilePath(), mod->enabled(), true });
                }
            });
            connect(hashTask.get(), &Task::failed, this, &FlamePackExportTask::emitFailed);
            hashingTask->addTask(hashTask);
        }
    }
    auto progressStep = std::make_shared<TaskStepProgress>();
    connect(hashingTask.get(), &Task::finished, this, [this, progressStep] {
        progressStep->state = TaskStepState::Succeeded;
        propagateStepProgress(*progressStep);
    });

    connect(hashingTask.get(), &Task::succeeded, this, &FlamePackExportTask::resolveKnownFiles);
    connect(hashingTask.get(), &Task::failed, this, [this, progressStep](QString reason) {
        progressStep->state = TaskStepState::Failed;
        propagateStepProgress(*progressStep);
        emitFailed(reason);
    });
    connect(hashingTask.get(), &Task::stepProgress, this, &FlamePackExportTask::propagateStepProgress);

    connect(hashingTask.get(), &Task::progress, this, [this, progressStep](qint64 current, qint64 total) {
        progressStep->update(current, total);
        propagateStepProgress(*progressStep);
    });
    connect(hashingTask.get(), &Task::status, this, [this, progressStep](QString status) {
        progressStep->status = status;
        propagateStepProgress(*progressStep);
    });
    connect(hashingTask.get(), &Task::aborted, this, &FlamePackExportTask::emitAborted);
    hashingTask->start();
}

void FlamePackExportTask::resolveKnownFiles()
{
    if (knownFiles.isEmpty()) {
        makeApiRequest();
        return;
    }

    setStatus(tr("Looking up saved CurseForge file IDs..."));
    QStringList fileIds;
    for (const auto id : knownFiles.uniqueKeys()) fileIds.append(QString::number(id));
    auto [filesTask, response] = api.getFiles(fileIds);
    task = filesTask;
    connect(filesTask.get(), &Task::succeeded, this, [this, response] {
        QList<Candidate> candidates;
        for (const auto& entry : QJsonDocument::fromJson(*response).object().value("data").toArray()) {
            const auto file = entry.toObject();
            const auto sha1 = availableSha1(file);
            if (sha1.isEmpty()) continue;
            const auto fileId = file["id"].toInt();
            const auto addonId = file["modId"].toInt();
            for (const auto& local : knownFiles.values(fileId)) {
                if (local.addonId == addonId)
                    candidates.append({ local, sha1, addonId, fileId });
            }
        }
        verifyCandidates(candidates);
        pendingHashes.removeIf([this](auto it) { return resolvedFiles.contains(it.value().path); });
        makeApiRequest();
    });
    connect(filesTask.get(), &Task::failed, this, &FlamePackExportTask::makeApiRequest);
    connect(filesTask.get(), &Task::aborted, this, &FlamePackExportTask::emitAborted);
    filesTask->start();
}

void FlamePackExportTask::verifyCandidates(QList<Candidate>& candidates)
{
    setStatus(tr("Verifying CurseForge file matches..."));
    processFiles(candidates, [](Candidate& candidate) {
        const auto localSha1 = Hashing::hash(candidate.local.path, Hashing::Algorithm::Sha1);
        candidate.verified = localSha1.compare(candidate.remoteSha1, Qt::CaseInsensitive) == 0;
    });
    for (const auto& candidate : candidates) {
        if (!candidate.verified) {
            qWarning() << "Ignoring CurseForge file with a different SHA-1:" << candidate.local.path << candidate.version;
            continue;
        }
        if (!resolvedFiles.contains(candidate.local.path))
            resolvedFiles.insert(candidate.local.path, { candidate.addonId, candidate.version,
                                                         candidate.local.enabled, candidate.local.isMod });
    }
}

void FlamePackExportTask::makeApiRequest()
{
    if (pendingHashes.isEmpty()) {
        getProjectsInfo();
        return;
    }

    setStatus(tr("Finding versions for hashes..."));
    setProgress(2, 5);

    QList<uint> fingerprints;
    for (const auto& murmur : pendingHashes.uniqueKeys()) {
        fingerprints.push_back(murmur.toUInt());
    }

    auto [matchTask, response] = api.matchFingerprints(fingerprints);
    task = matchTask;

    connect(task.get(), &Task::succeeded, this, [this, response] {
        QJsonParseError parseError{};
        QJsonDocument doc = QJsonDocument::fromJson(*response, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            qWarning() << "Error while parsing JSON response from CurseForge::CurrentVersions at" << parseError.offset
                       << "reason:" << parseError.errorString();
            qWarning() << *response;

            emitFailed(parseError.errorString());
            return;
        }

        try {
            auto docObj = Json::requireObject(doc);
            auto dataObj = Json::requireObject(docObj, "data");
            auto dataArr = Json::requireArray(dataObj, "exactMatches");

            if (dataArr.isEmpty()) {
                qWarning() << "No matches found for fingerprint search!";

                getProjectsInfo();
                return;
            }
            QList<Candidate> candidates;
            for (auto match : dataArr) {
                auto matchObj = match.toObject();
                auto fileObj = matchObj["file"].toObject();

                if (matchObj.isEmpty() || fileObj.isEmpty()) {
                    qWarning() << "Fingerprint match is empty!";

                    continue;
                }

                const auto sha1 = availableSha1(fileObj);
                if (sha1.isEmpty())
                    continue;

                const auto fingerprint = QString::number(fileObj["fileFingerprint"].toInteger());
                const auto addonId = Json::requireInteger(fileObj, "modId");
                const auto version = Json::requireInteger(fileObj, "id");
                if (addonId <= 0 || version <= 0)
                    continue;
                for (const auto& local : pendingHashes.values(fingerprint))
                    candidates.append({ local, sha1, addonId, version });
            }

            verifyCandidates(candidates);

        } catch (Json::JsonException& e) {
            qDebug() << e.cause();
            qDebug() << doc;
        }
        pendingHashes.clear();
        getProjectsInfo();
    });
    connect(task.get(), &Task::failed, this, &FlamePackExportTask::getProjectsInfo);
    connect(task.get(), &Task::aborted, this, &FlamePackExportTask::emitAborted);
    task->start();
}

void FlamePackExportTask::getProjectsInfo()
{
    setStatus(tr("Finding project info from CurseForge..."));
    setProgress(3, 5);
    QStringList addonIds;
    for (const auto& resolved : resolvedFiles) {
        if (resolved.slug.isEmpty()) {
            addonIds << QString::number(resolved.addonId);
        }
    }

    Task::Ptr projTask;
    QByteArray* response;

    if (addonIds.isEmpty()) {
        buildZip();
        return;
    } else if (addonIds.size() == 1) {
        std::tie(projTask, response) = api.getProject(*addonIds.begin());
    } else {
        std::tie(projTask, response) = api.getProjects(addonIds);
    }

    connect(projTask.get(), &Task::succeeded, this, [this, response, addonIds] {
        QJsonParseError parseError{};
        auto doc = QJsonDocument::fromJson(*response, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            qWarning() << "Error while parsing JSON response from CurseForge projects task at" << parseError.offset
                       << "reason:" << parseError.errorString();
            qWarning() << *response;
            emitFailed(parseError.errorString());
            return;
        }

        try {
            QJsonArray entries;
            if (addonIds.size() == 1)
                entries = { Json::requireObject(Json::requireObject(doc), "data") };
            else
                entries = Json::requireArray(Json::requireObject(doc), "data");

            for (auto entry : entries) {
                auto entryObj = Json::requireObject(entry);

                try {
                    setStatus(tr("Parsing API response from CurseForge for '%1'...").arg(Json::requireString(entryObj, "name")));

                    ModPlatform::IndexedPack pack;
                    FlameMod::loadIndexedPack(pack, entryObj);
                    for (auto key : resolvedFiles.keys()) {
                        auto val = resolvedFiles.value(key);
                        if (val.addonId == pack.addonId) {
                            val.name = pack.name;
                            val.slug = pack.slug;
                            QStringList authors;
                            for (auto author : pack.authors)
                                authors << author.name;

                            val.authors = authors.join(", ");
                            resolvedFiles[key] = val;
                        }
                    }

                } catch (Json::JsonException& e) {
                    qDebug() << e.cause();
                    qDebug() << entries;
                }
            }
        } catch (Json::JsonException& e) {
            qDebug() << e.cause();
            qDebug() << doc;
        }
        buildZip();
    });
    connect(projTask.get(), &Task::failed, this, &FlamePackExportTask::emitFailed);
    connect(projTask.get(), &Task::aborted, this, &FlamePackExportTask::emitAborted);
    task.reset(projTask);
    task->start();
}

void FlamePackExportTask::buildZip()
{
    QStringList unresolved;
    for (const auto& entry : files) {
        const auto relative = m_gameRoot.relativeFilePath(entry.absoluteFilePath());
        if (!(relative.startsWith("mods/") || relative.startsWith("coremods/") || relative.startsWith("nilmods/"))) continue;
        auto suffix = entry.suffix();
        if (suffix == "disabled") suffix = QFileInfo(entry.completeBaseName()).suffix();
        if (!QStringList{ "jar", "zip", "litemod", "nilmod" }.contains(suffix.toLower())) continue;
        if (!resolvedFiles.contains(entry.absoluteFilePath())) unresolved.append(relative);
    }
    if (m_options.modMode == "auto" && !unresolved.isEmpty())
        qWarning() << "CurseForge did not match these files. They will be bundled in overrides/:" << unresolved;
    if (m_options.modMode == "links") {
        QStringList unbound;
        for (const auto& entry : files) {
            const auto relative = m_gameRoot.relativeFilePath(entry.absoluteFilePath());
            if (!(relative.startsWith("mods/") || relative.startsWith("coremods/") || relative.startsWith("nilmods/"))) continue;
            auto suffix = entry.suffix();
            if (suffix == "disabled") suffix = QFileInfo(entry.completeBaseName()).suffix();
            if (!QStringList{ "jar", "zip", "litemod", "nilmod" }.contains(suffix.toLower())) continue;
            const auto match = resolvedFiles.constFind(entry.absoluteFilePath());
            if (match == resolvedFiles.cend() || match->addonId <= 0 || match->version <= 0 ||
                (!match->enabled && !m_options.optionalFiles)) unbound.append(relative);
        }
        if (!unbound.isEmpty()) {
            emitFailed(tr("These mods have no verified CurseForge link (disabled mods require optional resources). Bind the correct platform version, exclude them, or use bundled export:\n%1").arg(unbound.join('\n')));
            return;
        }
    }

    setStatus(tr("Adding files..."));
    setProgress(4, 5);

    auto zipTask = makeShared<MMCZip::ExportToZipTask>(m_options.output, m_gameRoot, files, "overrides/", true);
    zipTask->addExtraFile("manifest.json", generateIndex());
    zipTask->addExtraFile("modlist.html", generateHTML());
    for (const auto& entry : rootExtraFiles) {
        QFile f(entry.first);
        if (!f.open(QIODevice::ReadOnly)) {
            qWarning() << "Could not open extra export file:" << entry.first;
            continue;
        }
        auto data = f.readAll();
        if (f.error() != QFileDevice::NoError) {
            qWarning() << "Could not read extra export file:" << entry.first;
            continue;
        }
        zipTask->addExtraFile(entry.second, data);
    }

    QStringList exclude;
    std::transform(resolvedFiles.keyBegin(), resolvedFiles.keyEnd(), std::back_insert_iterator(exclude),
                   [this](QString file) { return m_gameRoot.relativeFilePath(file); });
    zipTask->setExcludeFiles(exclude);

    auto progressStep = std::make_shared<TaskStepProgress>();
    connect(zipTask.get(), &Task::finished, this, [this, progressStep] {
        progressStep->state = TaskStepState::Succeeded;
        propagateStepProgress(*progressStep);
    });

    connect(zipTask.get(), &Task::succeeded, this, &FlamePackExportTask::emitSucceeded);
    connect(zipTask.get(), &Task::aborted, this, &FlamePackExportTask::emitAborted);
    connect(zipTask.get(), &Task::failed, this, [this, progressStep](QString reason) {
        progressStep->state = TaskStepState::Failed;
        propagateStepProgress(*progressStep);
        emitFailed(reason);
    });
    connect(zipTask.get(), &Task::stepProgress, this, &FlamePackExportTask::propagateStepProgress);

    connect(zipTask.get(), &Task::progress, this, [this, progressStep](qint64 current, qint64 total) {
        progressStep->update(current, total);
        propagateStepProgress(*progressStep);
    });
    connect(zipTask.get(), &Task::status, this, [this, progressStep](QString status) {
        progressStep->status = status;
        propagateStepProgress(*progressStep);
    });
    task.reset(zipTask);
    zipTask->start();
}

QByteArray FlamePackExportTask::generateIndex()
{
    QJsonObject obj;
    obj["manifestType"] = "minecraftModpack";
    obj["manifestVersion"] = 1;
    obj["name"] = m_options.name;
    obj["version"] = m_options.version;
    obj["author"] = m_options.author;
    obj["overrides"] = "overrides";

    QJsonObject version;

    auto profile = m_options.instance->getPackProfile();
    // collect all supported components
    const ComponentPtr minecraft = profile->getComponent("net.minecraft");
    const ComponentPtr quilt = profile->getComponent("org.quiltmc.quilt-loader");
    const ComponentPtr fabric = profile->getComponent("net.fabricmc.fabric-loader");
    const ComponentPtr forge = profile->getComponent("net.minecraftforge");
    const ComponentPtr neoforge = profile->getComponent("net.neoforged");

    // convert all available components to mrpack dependencies
    if (minecraft != nullptr)
        version["version"] = minecraft->m_version;
    QString id;
    if (quilt != nullptr)
        id = "quilt-" + quilt->m_version;
    else if (fabric != nullptr)
        id = "fabric-" + fabric->m_version;
    else if (forge != nullptr)
        id = "forge-" + forge->m_version;
    else if (neoforge != nullptr) {
        id = "neoforge-";
        if (minecraft->m_version == "1.20.1")
            id += "1.20.1-";
        id += neoforge->m_version;
    }
    version["modLoaders"] = QJsonArray();
    if (!id.isEmpty()) {
        QJsonObject loader;
        loader["id"] = id;
        loader["primary"] = true;
        version["modLoaders"] = QJsonArray({ loader });
    }

    if (m_options.recommendedRAM > 0)
        version["recommendedRam"] = m_options.recommendedRAM;

    obj["minecraft"] = version;

    QJsonArray manifestFiles;
    for (auto mod : resolvedFiles) {
        QJsonObject file;
        file["projectID"] = mod.addonId;
        file["fileID"] = mod.version;
        file["required"] = mod.enabled || !m_options.optionalFiles;
        manifestFiles << file;
    }
    obj["files"] = manifestFiles;

    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QByteArray FlamePackExportTask::generateHTML()
{
    QString content = "";
    for (auto mod : resolvedFiles) {
        if (mod.isMod) {
            content += QString(TEMPLATE)
                           .replace("{name}", mod.name.toHtmlEscaped())
                           .replace("{url}", ModPlatform::getMetaURL(ModPlatform::ResourceProvider::FLAME, mod.addonId).toHtmlEscaped())
                           .replace("{authors}", !mod.authors.isEmpty() ? QString(" (by %1)").arg(mod.authors).toHtmlEscaped() : "");
        }
    }
    content = "<ul>" + content + "</ul>";
    return content.toUtf8();
}
