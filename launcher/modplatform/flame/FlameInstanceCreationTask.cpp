// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "FlameInstanceCreationTask.h"
#include "cli/ScopedUserInteraction.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include "InstanceTask.h"
#include "QObjectPtr.h"
#include "minecraft/mod/tasks/LocalResourceUpdateTask.h"
#include "modplatform/flame/FileResolvingTask.h"
#include "modplatform/flame/FlameAPI.h"
#include "modplatform/flame/FlameModIndex.h"
#include "modplatform/flame/PackManifest.h"

#include "Application.h"
#include "SharedResources.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "Json.h"

#include "minecraft/MinecraftInstance.h"
#include "minecraft/MirrorDownload.h"
#include "minecraft/PackProfile.h"

#include "modplatform/helpers/OverrideUtils.h"

#include "settings/INISettingsObject.h"

#include "SysInfo.h"
#include "tasks/ConcurrentTask.h"
#include "ui/dialogs/BlockedModsDialog.h"
#include "cli/HeadlessBlockedMods.h"
#include "ui/dialogs/CustomMessageBox.h"

#include <QDebug>
#include <QFileInfo>

#include "HardwareInfo.h"
#include "meta/Index.h"
#include "minecraft/World.h"
#include "minecraft/mod/tasks/LocalResourceParse.h"
#include "net/ApiRequest.h"
#include "ui/pages/modplatform/OptionalModDialog.h"

static const FlameAPI api;

namespace {
/// Hash one file and compare it with the expected hex digest.
bool fileMatchesHash(const QString& path, const QString& hashType, const QString& expected)
{
    if (expected.isEmpty())
        return false;

    QCryptographicHash::Algorithm algorithm = QCryptographicHash::Sha1;
    if (hashType.compare(QStringLiteral("md5"), Qt::CaseInsensitive) == 0)
        algorithm = QCryptographicHash::Md5;
    else if (hashType.compare(QStringLiteral("sha256"), Qt::CaseInsensitive) == 0)
        algorithm = QCryptographicHash::Sha256;
    else if (hashType.compare(QStringLiteral("sha512"), Qt::CaseInsensitive) == 0)
        algorithm = QCryptographicHash::Sha512;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;

    QCryptographicHash hash(algorithm);
    if (!hash.addData(&file))
        return false;

    return QString::fromLatin1(hash.result().toHex()).compare(expected, Qt::CaseInsensitive) == 0;
}
}  // namespace

bool FlameCreationTask::abort()
{
    if (!canAbort())
        return false;

    if (m_processUpdateFileInfoJob && m_processUpdateFileInfoJob->isRunning()) {
        const auto job = m_processUpdateFileInfoJob;
        job->abort();
    }
    if (m_filesJob && m_filesJob->isRunning()) {
        const auto job = m_filesJob;
        job->abort();
    }
    if (m_modIdResolver && m_modIdResolver->isRunning()) {
        const auto resolver = m_modIdResolver;
        resolver->abort();
    }

    return InstanceCreationTask::abort();
}

QList<Task*> FlameCreationTask::getSubTasks() const
{
    auto result = InstanceCreationTask::getSubTasks();
    if (m_processUpdateFileInfoJob)
        result.append(m_processUpdateFileInfoJob.get());
    if (m_filesJob)
        result.append(m_filesJob.get());
    if (m_modIdResolver)
        result.append(m_modIdResolver.get());
    return result;
}

bool FlameCreationTask::updateInstance()
{
    auto channelScope = installScope();
    auto instance_list = APPLICATION->instances();

    // FIXME: How to handle situations when there's more than one install already for a given modpack?
    QPointer<BaseInstance> inst;
    if (auto original_id = originalInstanceID(); !original_id.isEmpty()) {
        inst = instance_list->getInstanceById(original_id);
        if (!inst || inst->isRunning()) {
            m_abort = true;
            return false;
        }
    } else {
        inst = instance_list->getInstanceByManagedName(originalName());

        if (!inst) {
            inst = instance_list->getInstanceById(originalName());

            if (!inst)
                return false;
        }
    }

    QString index_path(FS::PathCombine(m_stagingPath, "manifest.json"));

    try {
        Flame::loadManifest(m_pack, index_path);
    } catch (const JSONValidationError& e) {
        setError(tr("The modpack manifest.json is invalid. Ask the pack author to correct this file:\n") + e.cause());
        return false;
    }

    auto version_id = inst->getManagedPackVersionName();
    auto version_str = !version_id.isEmpty() ? tr(" (version %1)").arg(version_id) : "";

    if (shouldConfirmUpdate()) {
        auto should_update = askIfShouldUpdate(m_parent, version_str);
        if (should_update == ShouldUpdate::SkipUpdating)
            return false;
        if (should_update == ShouldUpdate::Cancel) {
            m_abort = true;
            return false;
        }
    }

    // The confirmation dialog runs a nested event loop. A store change may
    // have removed the instance, or a launch may have started in the meantime.
    if (!inst || inst->isRunning()) {
        m_abort = true;
        return false;
    }
    QDir old_inst_dir(inst->instanceRoot());

    QString old_index_folder(FS::PathCombine(old_inst_dir.absolutePath(), "flame"));
    QString old_index_path(FS::PathCombine(old_index_folder, "manifest.json"));

    QFileInfo old_index_file(old_index_path);
    if (old_index_file.exists()) {
        Flame::Manifest old_pack;
        try {
            Flame::loadManifest(old_pack, old_index_path);
        } catch (const JSONValidationError& e) {
            setError(tr("Invalid installed pack manifest: %1").arg(e.cause()));
            return false;
        }

        auto& old_files = old_pack.files;

        auto& files = m_pack.files;

        // Remove repeated files, we don't need to download them!
        for (auto it = files.begin(); it != files.end();) {
            const auto previous = old_files.constFind(it.key());
            if (previous != old_files.cend() && previous->projectId == it->projectId) {
                old_files.remove(it.key());
                it = files.erase(it);
            } else {
                ++it;
            }
        }

        QDir old_minecraft_dir(inst->gameRoot());

        // We will remove all the previous overrides, to prevent duplicate files!
        // TODO: Currently 'overrides' will always override the stuff on update. How do we preserve unchanged overrides?
        // FIXME: We may want to do something about disabled mods.
        auto old_overrides = Override::readOverrides("overrides", old_index_folder);
        for (const auto& entry : old_overrides) {
            scheduleToDelete(m_parent, old_minecraft_dir, entry);
        }

        // Remove remaining old files (we need to do an API request to know which ids are which files...)
        QStringList fileIds;

        for (auto& file : old_files) {
            fileIds.append(QString::number(file.fileId));
        }

        if (!fileIds.isEmpty()) {
            auto [job, raw_response] = api.getFiles(fileIds);

            QEventLoop loop;

            connect(job.get(), &Task::succeeded, this, [this, raw_response, fileIds, old_inst_dir, &old_files, old_minecraft_dir] {
                // Parse the API response
                QJsonParseError parse_error{};
                auto doc = QJsonDocument::fromJson(*raw_response, &parse_error);
                if (parse_error.error != QJsonParseError::NoError) {
                    qWarning() << "Error while parsing JSON response from Flame files task at" << parse_error.offset
                               << "reason:" << parse_error.errorString();
                    qWarning() << *raw_response;
                    return;
                }

                try {
                    QJsonArray entries;
                    if (fileIds.size() == 1)
                        entries = { Json::requireObject(Json::requireObject(doc), "data") };
                    else
                        entries = Json::requireArray(Json::requireObject(doc), "data");

                    for (auto entry : entries) {
                        auto entry_obj = Json::requireObject(entry);

                        Flame::File file;
                        // We don't care about blocked mods, we just need local data to delete the file
                        file.version = FlameMod::loadIndexedPackVersion(entry_obj);
                        auto id = Json::requireInteger(entry_obj, "id");
                        if (old_files.contains(id)) old_files[id].version = file.version;
                    }
                } catch (Json::JsonException& e) {
                    qCritical() << e.cause() << e.what();
                }

                // Delete the files
                for (auto& file : old_files) {
                    if (file.version.fileName.isEmpty() || file.targetFolder.isEmpty())
                        continue;

                    QString relative_path(FS::PathCombine(file.targetFolder, file.version.fileName));
                    scheduleToDelete(m_parent, old_minecraft_dir, relative_path, true);
                }
            });
            connect(job.get(), &Task::failed, this, [](QString reason) { qCritical() << "Failed to get files:" << reason; });
            connect(job.get(), &Task::finished, &loop, &QEventLoop::quit);

            m_processUpdateFileInfoJob = job;
            job->start();

            if (!job->isFinished())
                loop.exec();

            m_processUpdateFileInfoJob = nullptr;
        }
    } else {
        if (APPLICATION->isHeadless()) {
            if (!headlessConfirm(tr("The old pack index is missing; updating may duplicate files. Continue?"))) {
                m_abort = true; return false;
            }
        } else {
        // We don't have an old index file, so we may duplicate stuff!
        auto dialog = CustomMessageBox::selectable(m_parent, tr("No index file."),
                                                   tr("We couldn't find a suitable index file for the older version. This may cause some "
                                                      "of the files to be duplicated. Do you want to continue?"),
                                                   QMessageBox::Warning, QMessageBox::Ok | QMessageBox::Cancel);

        if (dialog->exec() == QDialog::DialogCode::Rejected) {
            m_abort = true;
            return false;
        }
        }
    }

    if (!inst || inst->isRunning()) {
        m_abort = true;
        return false;
    }
    if (reserveUpdate && !reserveUpdate(inst)) { m_abort = true; return false; }
    bindUpdate(inst);
    qDebug() << "Will override instance!";


    // We let it go through the createInstance() stage, just with a couple modifications for updating
    return false;
}

QString FlameCreationTask::getVersionForLoader(QString uid, QString loaderType, QString loaderVersion, QString mcVersion)
{
    if (loaderVersion == "recommended") {
        auto vlist = APPLICATION->metadataIndex()->get(uid);
        if (!vlist) {
            setError(tr("Failed to get local metadata index for %1").arg(uid));
            return {};
        }

        if (!vlist->isLoaded()) {
            QEventLoop loadVersionLoop;
            auto task = vlist->getLoadTask();
            connect(task.get(), &Task::finished, &loadVersionLoop, &QEventLoop::quit);
            if (!task->isRunning())
                task->start();

            if (!task->isFinished())
                loadVersionLoop.exec();
        }

        for (auto version : vlist->versions()) {
            // first recommended build we find, we use.
            if (!version->isRecommended())
                continue;
            auto reqs = version->requiredSet();

            // filter by minecraft version, if the loader depends on a certain version.
            // not all mod loaders depend on a given Minecraft version, so we won't do this
            // filtering for those loaders.
            if (loaderType == "forge" || loaderType == "neoforge") {
                auto iter = std::find_if(reqs.begin(), reqs.end(), [mcVersion](const Meta::Require& req) {
                    return req.uid == "net.minecraft" && req.equalsVersion == mcVersion;
                });
                if (iter == reqs.end())
                    continue;
            }
            return version->descriptor();
        }

        setError(tr("Failed to find version for %1 loader").arg(loaderType));
        return {};
    }

    if (loaderVersion.isEmpty()) {
        emitFailed(tr("No loader version set for modpack!"));
        return {};
    }

    return loaderVersion;
}

std::unique_ptr<BaseInstance> FlameCreationTask::createInstance()
{
    auto channelScope = installScope();
    QEventLoop loop;

    QString parent_folder(FS::PathCombine(m_stagingPath, "flame"));

    try {
        QString index_path(FS::PathCombine(m_stagingPath, "manifest.json"));
        if (!m_pack.is_loaded)
            Flame::loadManifest(m_pack, index_path);

        // Keep index file in case we need it some other time (like when changing versions)
        QString new_index_place(FS::PathCombine(parent_folder, "manifest.json"));
        FS::ensureFilePathExists(new_index_place);
        FS::move(index_path, new_index_place);

    } catch (const JSONValidationError& e) {
        setError(tr("The modpack manifest.json is invalid. Ask the pack author to correct this file:\n") + e.cause());
        return nullptr;
    }

    if (!m_pack.overrides.isEmpty()) {
        QString overridePath = FS::PathCombine(m_stagingPath, m_pack.overrides);
        if (QFile::exists(overridePath)) {
            // Create a list of overrides in "overrides.txt" inside flame/
            Override::createOverrides("overrides", parent_folder, overridePath);

            QString mcPath = FS::PathCombine(m_stagingPath, "minecraft");
            if (!FS::move(overridePath, mcPath)) {
                setError(tr("Could not rename the overrides folder:\n") + m_pack.overrides);
                return nullptr;
            }
        } else {
            logWarning(
                tr("The specified overrides folder (%1) is missing. Maybe the modpack was already used before?").arg(m_pack.overrides));
        }
    }

    QString loaderType;
    QString loaderUid;
    QString loaderVersion;

    for (auto& loader : m_pack.minecraft.modLoaders) {
        auto id = loader.id;
        if (id.startsWith("neoforge-")) {
            id.remove("neoforge-");
            if (id.startsWith("1.20.1-"))
                id.remove("1.20.1-");  // this is a mess for curseforge
            loaderType = "neoforge";
            loaderUid = "net.neoforged";
        } else if (id.startsWith("forge-")) {
            id.remove("forge-");
            loaderType = "forge";
            loaderUid = "net.minecraftforge";
        } else if (id.startsWith("fabric-")) {
            id.remove("fabric-");
            loaderType = "fabric";
            loaderUid = "net.fabricmc.fabric-loader";
        } else if (id.startsWith("quilt-")) {
            id.remove("quilt-");
            loaderType = "quilt";
            loaderUid = "org.quiltmc.quilt-loader";
        } else {
            logWarning(tr("Unknown mod loader in manifest: %1").arg(id));
            continue;
        }
        loaderVersion = id;
    }

    QString configPath = FS::PathCombine(m_stagingPath, "instance.cfg");
    auto instanceSettings = std::make_unique<INISettingsObject>(configPath);
    auto instance = std::make_unique<MinecraftInstance>(m_globalSettings, std::move(instanceSettings), m_stagingPath);
    auto mcVersion = m_pack.minecraft.version;

    // Hack to correct some 'special sauce'...
    if (mcVersion.endsWith('.')) {
        static const QRegularExpression s_regex("[.]+$");
        mcVersion.remove(s_regex);
        logWarning(tr("Mysterious trailing dots removed from Minecraft version while importing pack."));
    }

    auto components = instance->getPackProfile();
    components->buildingFromScratch();
    components->setComponentVersion("net.minecraft", mcVersion, true);
    if (!loaderType.isEmpty()) {
        auto version = getVersionForLoader(loaderUid, loaderType, loaderVersion, mcVersion);
        if (version.isEmpty())
            return nullptr;
        components->setComponentVersion(loaderUid, version);
    }

    if (m_instIcon != "default") {
        instance->setIconKey(m_instIcon);
    } else {
        if (m_pack.name.contains("Direwolf20")) {
            instance->setIconKey("steve");
        } else if (m_pack.name.contains("FTB") || m_pack.name.contains("Feed The Beast")) {
            instance->setIconKey("ftb_logo");
        } else {
            instance->setIconKey("flame");
        }
    }

    int recommendedRAM = m_pack.minecraft.recommendedRAM;

    // only set memory if this is a fresh instance
    if (!shouldOverride() && recommendedRAM > 0) {
        const uint64_t sysMiB = HardwareInfo::totalRamMiB();
        const uint64_t max = sysMiB * 0.9;

        if (static_cast<uint64_t>(recommendedRAM) > max) {
            logWarning(tr("The recommended memory of the modpack exceeds 90% of your system RAM—reducing it from %1 MiB to %2 MiB!")
                           .arg(recommendedRAM)
                           .arg(max));
            recommendedRAM = max;
        }

        instance->settings()->set("OverrideMemory", true);
        instance->settings()->set("MaxMemAlloc", recommendedRAM);
    }

    QString jarmodsPath = FS::PathCombine(m_stagingPath, "minecraft", "jarmods");
    QFileInfo jarmodsInfo(jarmodsPath);
    if (jarmodsInfo.isDir()) {
        // install all the jar mods
        qDebug() << "Found jarmods:";
        QDir jarmodsDir(jarmodsPath);
        QStringList jarMods;
        for (const auto& info : jarmodsDir.entryInfoList(QDir::NoDotAndDotDot | QDir::Files)) {
            qDebug() << info.fileName();
            jarMods.push_back(info.absoluteFilePath());
        }
        auto profile = instance->getPackProfile();
        profile->installJarMods(jarMods);
        // nuke the original files
        FS::deletePath(jarmodsPath);
    }

    // Don't add managed info to packs without an ID (most likely imported from ZIP)
    if (!m_managedId.isEmpty())
        instance->setManagedPack("flame", m_managedId, m_pack.name, m_managedVersionId, m_pack.version);
    else
        instance->setManagedPack("flame", "", m_pack.name, "", m_pack.version);

    instance->setName(name());

    m_modIdResolver.reset(new Flame::FileResolvingTask(m_pack));
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::succeeded, this, [this, &loop] { idResolverSucceeded(loop); });
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::failed, [this, &loop](QString reason) {
        m_modIdResolver.reset();
        setError(tr("Unable to resolve mod IDs:\n") + reason);
        loop.quit();
    });
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::aborted, &loop, &QEventLoop::quit);
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::progress, this, &FlameCreationTask::setProgress);
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::status, this, &FlameCreationTask::setStatus);
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::stepProgress, this, &FlameCreationTask::propagateStepProgress);
    connect(m_modIdResolver.get(), &Flame::FileResolvingTask::details, this, &FlameCreationTask::setDetails);
    // The loop covers resolution, downloads and metadata, not just the resolver.
    // Start inside the loop so even a fully synchronous chain can quit it.
    QMetaObject::invokeMethod(&loop, [resolver = m_modIdResolver] { resolver->start(); }, Qt::QueuedConnection);

    loop.exec();

    bool did_succeed = getError().isEmpty();

    if (did_succeed) {
        return instance;
    }
    return nullptr;
}

void FlameCreationTask::idResolverSucceeded(QEventLoop& loop)
{
    auto channelScope = installScope();
    auto results = m_modIdResolver->getResults().files;

    QStringList optionalFiles;
    for (auto& result : results) {
        if (!result.required) {
            optionalFiles << FS::PathCombine(result.targetFolder, result.version.fileName);
        }
    }

    if (!optionalFiles.empty() && APPLICATION->isHeadless() && activeUserInteraction) {
        for (const auto& file : optionalFiles) {
            const auto choice = activeUserInteraction->select(tr("Enable optional file %1?").arg(file), QJsonArray{ "Enable", "Disable", "Cancel import" });
            if (!choice || *choice == 2) { emitAborted(); loop.quit(); return; }
            if (*choice == 0) m_selectedOptionalMods.append(file);
        }
    } else if (!optionalFiles.empty() && !APPLICATION->isHeadless()) {
        OptionalModDialog optionalModDialog(m_parent, optionalFiles);
        if (optionalModDialog.exec() == QDialog::Rejected) {
            emitAborted();
            loop.quit();
            return;
        }

        m_selectedOptionalMods = optionalModDialog.getResult();
    }

    // first check for blocked mods
    QList<BlockedMod> blocked_mods;
    auto anyBlocked = false;
    auto anyUnmatched = false;
    for (const auto& result : results.values()) {
        if (result.resourceType != ModPlatform::ResourceType::Mod) {
            m_otherResources.append(std::make_pair(result.version.fileName, result.targetFolder));
        }

        // skip optional mods that were not selected
        if (result.version.downloadUrl.isEmpty()) {
            BlockedMod blocked_mod;
            blocked_mod.name = FS::RemoveInvalidPathChars(result.version.fileName);
            blocked_mod.websiteUrl = QString("%1/download/%2").arg(result.pack.websiteUrl, QString::number(result.fileId));
            blocked_mod.hash = result.version.hash;
            blocked_mod.matched = false;
            blocked_mod.localPath = "";
            blocked_mod.targetFolder = result.targetFolder;
            auto relpath = FS::PathCombine(result.targetFolder, blocked_mod.name);
            blocked_mod.disabled = !result.required && !m_selectedOptionalMods.contains(relpath);

            // The user may already have downloaded this file into their download
            // folder from an earlier attempt: use it instead of asking again.
            const auto localCopy = findLocalCopy(result);
            if (!localCopy.isEmpty()) {
                blocked_mod.matched = true;
                blocked_mod.localPath = localCopy;
                qDebug() << "Found blocked mod" << blocked_mod.name << "in the download folder:" << localCopy;
            } else {
                anyUnmatched = true;
            }

            blocked_mods.append(blocked_mod);

            anyBlocked = true;
        }
    }
    if (anyBlocked && !anyUnmatched) {
        // Everything is already available locally, no dialog needed.
        qDebug() << "All blocked mods were found locally, copying them into the instance";
        copyBlockedMods(blocked_mods);
        setupDownloadJob(loop);
        return;
    }
    if (anyBlocked) {
        qWarning() << "Blocked mods found, displaying mod list";

        QString headlessError;
        const bool accepted = [&] {
            if (APPLICATION->isHeadless()) return resolveHeadlessBlockedMods(blocked_mods, "sha1", headlessError);
            BlockedModsDialog message_dialog(m_parent, tr("Blocked mods found"),
                                         tr("The following files are not available for download in third party launchers.<br/>"
                                            "You will need to manually download them and add them to the instance."),
                                         blocked_mods);

        message_dialog.setModal(true);

            return message_dialog.exec() != 0;
        }();
        if (accepted) {
            qDebug() << "Post dialog blocked mods list:" << blocked_mods;
            copyBlockedMods(blocked_mods);
            setupDownloadJob(loop);
        } else {
            m_modIdResolver.reset();
            setError(headlessError.isEmpty() ? "Canceled" : headlessError);
            loop.quit();
        }
    } else {
        setupDownloadJob(loop);
    }
}

void FlameCreationTask::setupDownloadJob(QEventLoop& loop)
{
    m_filesJob.reset(new NetJob(tr("Mod Download Flame"), APPLICATION->network()));
    auto results = m_modIdResolver->getResults().files;
    const auto mirror = MirrorDownload::resolve(APPLICATION->settings());

    for (const auto& result : results) {
        auto fileName = result.version.fileName;
        fileName = FS::RemoveInvalidPathChars(fileName);
        auto relpath = FS::PathCombine(result.targetFolder, fileName);

        if (!result.required && !m_selectedOptionalMods.contains(relpath)) {
            relpath += ".disabled";
        }

        relpath = FS::PathCombine("minecraft", relpath);
        auto path = FS::PathCombine(m_stagingPath, relpath);

        if (result.version.downloadUrl.isEmpty())
            continue;

        // The file may already be there: shipped by the pack overrides, supplied
        // manually after a failed download, or downloaded by a previous attempt.
        if (isFileAlreadyPresent(result, path)) {
            qDebug() << "Skipping already present file" << path;
            continue;
        }

        // Blocked-mod files are often already sitting in the user's downloads
        // folder (that is where the manual download flow puts them). Prefer such
        // a local copy over downloading the Modrinth substitute.
        if (result.fromModrinthFallback) {
            const auto local = findLocalCopy(result);
            if (!local.isEmpty()) {
                FS::ensureFilePathExists(path);
                if (FS::copy(local, path)()) {
                    SharedResources::remember(local, result.version.hash);
                    qDebug() << "Using local copy of" << fileName << "from" << local;
                    continue;
                }
                qWarning() << "Found a local copy of" << fileName << "at" << local << "but could not copy it to" << path;
            }
        }

        // Modrinth fallback URLs point at cdn.modrinth.com; honour the optional
        // CDN override so users behind a blocked/slow CDN can reroute them.
        const auto urls = MirrorDownload::downloadUrls(result.version.downloadUrl, mirror);
        const QString url = urls.constFirst();
        qDebug() << "Will download" << url << "to" << path;
        auto dl = Net::ApiRequest::makeFile(QUrl(url), path);
        MirrorDownload::configureFallbacks(dl.get(), result.version.downloadUrl, mirror);
        if (!result.modrinthFallbackUrl.isEmpty()) {
            auto fallbackUrls = dl->downloadUrls();
            fallbackUrls.removeFirst();
            fallbackUrls.prepend(QUrl(result.modrinthFallbackUrl));
            dl->setFallbackUrls(fallbackUrls);
        }
        if (!result.version.hash.isEmpty())
            dl->setExpectedIntegrity(result.version.hash_type, result.version.hash, result.version.fileSize);
        if (!SharedResources::restoreOrTrack(dl.get(), path, result.version.hash))
            m_filesJob->addNetAction(dl);
    }

    connect(m_filesJob.get(), &NetJob::succeeded, this, [this, &loop]() {
        m_filesJob.reset();
        validateOtherResources(loop);
    });
    connect(m_filesJob.get(), &NetJob::failed, this, [this, &loop](QString reason) { onDownloadFailed(reason, loop); });
    connect(m_filesJob.get(), &NetJob::aborted, this, [this, &loop]() {
        m_filesJob.reset();
        loop.quit();
    });
    connect(m_filesJob.get(), &NetJob::progress, this, [this](qint64 current, qint64 total) {
        setDetails(tr("%1 out of %2 complete").arg(current).arg(total));
        setProgress(current, total);
    });
    connect(m_filesJob.get(), &Task::transferRate, this, &Task::setTransferRate);
    connect(m_filesJob.get(), &NetJob::stepProgress, this, &FlameCreationTask::propagateStepProgress);

    setStatus(tr("Downloading mods..."));
    m_filesJob->start();
}

bool FlameCreationTask::isFileAlreadyPresent(const Flame::File& file, const QString& path) const
{
    QFileInfo info(path);
    if (!info.exists() || !info.isFile() || info.size() == 0)
        return false;

    // Without size information the best we have is the assumption that an
    // existing file came from a good source.
    if (file.version.fileSize < 0)
        return true;

    return info.size() == file.version.fileSize;
}

QString FlameCreationTask::findLocalCopy(const Flame::File& file) const
{
    const auto expected = file.version.hash;
    if (const auto cached = SharedResources::find(expected); !cached.isEmpty())
        return cached;
    if (expected.isEmpty())
        return {};

    const auto& hashType = file.version.hash_type;
    const QString fileName = FS::RemoveInvalidPathChars(file.version.fileName);

    // Same locations the blocked-mods dialog watches, so files the user has
    // already downloaded for previous attempts are picked up here.
    QStringList directories;
    const auto downloadsDir = APPLICATION->settings()->get("DownloadsDir").toString();
    if (!downloadsDir.isEmpty())
        directories << downloadsDir;
    const auto centralModsDir = APPLICATION->settings()->get("CentralModsDir").toString();
    if (!centralModsDir.isEmpty())
        directories << centralModsDir;
    directories << QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    directories.removeAll(QString());
    directories.removeDuplicates();

    const bool recursiveDownloads = APPLICATION->settings()->get("DownloadsDirWatchRecursive").toBool();

    for (const auto& directory : directories) {
        QFileInfo dirInfo(directory);
        if (!dirInfo.isDir() || !dirInfo.isReadable())
            continue;

        // 1) The file with the expected name, next to the download folder root.
        const auto direct = QDir(directory).absoluteFilePath(fileName);
        if (QFileInfo::exists(direct) && fileMatchesHash(direct, hashType, expected))
            return direct;

        // 2) Same name somewhere below it. The central mods folder is always
        // searched recursively; the downloads folder only when the user asked for
        // it, since it can be huge.
        const bool recursive = directory != downloadsDir || recursiveDownloads;
        if (recursive) {
            int examined = 0;
            QDirIterator it(directory, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext() && examined++ < 5000) {
                const auto candidate = it.next();
                if (QFileInfo(candidate).fileName().compare(fileName, Qt::CaseInsensitive) != 0)
                    continue;
                if (fileMatchesHash(candidate, hashType, expected))
                    return candidate;
            }
        }

        // 3) Same size, different name (browsers like to rename downloads).
        if (file.version.fileSize >= 0) {
            int examined = 0;
            const auto entries = QDir(directory).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name);
            for (const auto& entry : entries) {
                if (examined++ >= 5000)
                    break;
                if (entry.size() != file.version.fileSize)
                    continue;
                if (fileMatchesHash(entry.absoluteFilePath(), hashType, expected))
                    return entry.absoluteFilePath();
            }
        }
    }

    return {};
}

void FlameCreationTask::onDownloadFailed(const QString& reason, QEventLoop& loop)
{
    auto channelScope = installScope();
    auto failedUrls = m_filesJob->getFailedFiles();
    QHash<QString, QString> downloadErrors;
    for (auto* request : m_filesJob->getFailedActions())
        downloadErrors.insert(request->url().toString(), request->errorString());
    m_filesJob.reset();
    const auto mirror = MirrorDownload::resolve(APPLICATION->settings());

    if (m_blockedFallbackUsed) {
        setError(reason);
        loop.quit();
        return;
    }

    // Map the failed URLs back to manifest files so we can offer the same manual
    // download flow that is used for genuinely blocked CurseForge files.
    auto results = m_modIdResolver->getResults().files;
    QList<BlockedMod> blocked_mods;
    for (const auto& result : results) {
        if (result.version.downloadUrl.isEmpty())
            continue;

        const auto mirrorUrls = MirrorDownload::downloadUrls(result.version.downloadUrl, mirror);
        bool failed = false;
        for (const auto& mirrorUrl : mirrorUrls)
            failed = failed || failedUrls.contains(mirrorUrl);
        if (!failed)
            continue;

        auto fileName = FS::RemoveInvalidPathChars(result.version.fileName);
        BlockedMod blocked_mod;
        blocked_mod.name = fileName;
        blocked_mod.downloadUrl = result.version.downloadUrl;
        for (const auto& mirrorUrl : mirrorUrls) {
            if (downloadErrors.contains(mirrorUrl)) {
                blocked_mod.downloadError = downloadErrors.value(mirrorUrl);
                break;
            }
        }
        if (blocked_mod.downloadError.isEmpty())
            blocked_mod.downloadError = reason;
        blocked_mod.websiteUrl = QString("%1/download/%2").arg(result.pack.websiteUrl, QString::number(result.fileId));
        blocked_mod.hash = result.version.hash;
        blocked_mod.matched = false;
        blocked_mod.localPath = "";
        blocked_mod.targetFolder = result.targetFolder;
        blocked_mod.disabled = !result.required && !m_selectedOptionalMods.contains(FS::PathCombine(result.targetFolder, fileName));

        blocked_mods.append(blocked_mod);
    }

    if (blocked_mods.isEmpty()) {
        setError(reason);
        loop.quit();
        return;
    }

    qWarning() << "Downloads failed, offering manual download:" << blocked_mods;

    QString headlessError;
    const bool accepted = [&] {
        if (APPLICATION->isHeadless())
            return resolveHeadlessBlockedMods(blocked_mods, "sha1", headlessError);

        BlockedModsDialog message_dialog(m_parent, tr("Some files could not be downloaded"),
                                         tr("The following files could not be downloaded automatically.<br/>"
                                            "You can download them manually and add them to the instance."),
                                         blocked_mods);

        message_dialog.setModal(true);

        return message_dialog.exec() != 0;
    }();

    if (!accepted) {
        setError(headlessError.isEmpty() ? "Canceled" : headlessError);
        loop.quit();
        return;
    }

    copyBlockedMods(blocked_mods);
    m_blockedFallbackUsed = true;
    setupDownloadJob(loop);
}

/// @brief copy the matched blocked mods to the instance staging area
/// @param blocked_mods list of the blocked mods and their matched paths
void FlameCreationTask::copyBlockedMods(QList<BlockedMod> const& blocked_mods)
{
    setStatus(tr("Copying Blocked Mods..."));
    setAbortable(false);
    int i = 0;
    int total = blocked_mods.length();
    setProgress(i, total);
    for (auto const& mod : blocked_mods) {
        if (!mod.matched) {
            qDebug() << mod.name << "was not matched to a local file, skipping copy";
            continue;
        }

        auto destPath = FS::PathCombine(m_stagingPath, "minecraft", mod.targetFolder, mod.name);
        if (mod.disabled)
            destPath += ".disabled";

        setStatus(tr("Copying Blocked Mods (%1 out of %2 are done)").arg(QString::number(i), QString::number(total)));

        qDebug() << "Will try to copy" << mod.localPath << "to" << destPath;

        SharedResources::remember(mod.localPath, mod.hash);
        if (mod.move && mod.localPath != SharedResources::location(mod.hash)) {
            if (!FS::move(mod.localPath, destPath)) {
                qDebug() << "Move of" << mod.localPath << "to" << destPath << "Failed";
            }
        } else {
            if (!FS::copy(mod.localPath, destPath)()) {
                qDebug() << "Copy of" << mod.localPath << "to" << destPath << "Failed";
            }
        }

        i++;
        setProgress(i, total);
    }

    setAbortable(true);
}

void FlameCreationTask::validateOtherResources(QEventLoop& loop)
{
    qDebug() << "Validating whether other resources are in the right place";
    QStringList zipMods;
    for (auto [fileName, targetFolder] : m_otherResources) {
        qDebug() << "Checking" << fileName << "...";
        auto localPath = FS::PathCombine(m_stagingPath, "minecraft", targetFolder, fileName);

        /// @brief check the target and move the the file
        /// @return path where file can now be found
        auto validatePath = [&localPath, this](QString fileName, QString targetFolder, QString realTarget) {
            if (targetFolder != realTarget) {
                qDebug() << "Target folder of" << fileName << "is incorrect, it belongs in" << realTarget;
                auto destPath = FS::PathCombine(m_stagingPath, "minecraft", realTarget, fileName);
                qDebug() << "Moving" << localPath << "to" << destPath;
                if (FS::move(localPath, destPath)) {
                    return destPath;
                }
            } else {
                qDebug() << "Target folder of" << fileName << "is correct at" << targetFolder;
            }
            return localPath;
        };

        auto installWorld = [this](QString worldPath) {
            qDebug() << "Installing World from" << worldPath;
            QFileInfo worldFileInfo(worldPath);
            World w(worldFileInfo);
            if (!w.isValid()) {
                qDebug() << "World at" << worldPath << "is not valid, skipping install.";
            } else {
                w.install(FS::PathCombine(m_stagingPath, "minecraft", "saves"));
            }
        };

        QFileInfo localFileInfo(localPath);
        auto type = ResourceUtils::identify(localFileInfo);

        QString worldPath;

        switch (type) {
            case ModPlatform::ResourceType::Mod:
                validatePath(fileName, targetFolder, "mods");
                zipMods.push_back(fileName);
                break;
            case ModPlatform::ResourceType::ResourcePack:
                validatePath(fileName, targetFolder, "resourcepacks");
                break;
            case ModPlatform::ResourceType::TexturePack:
                validatePath(fileName, targetFolder, "texturepacks");
                break;
            case ModPlatform::ResourceType::DataPack:
                validatePath(fileName, targetFolder, "datapacks");
                break;
            case ModPlatform::ResourceType::ShaderPack:
                // in theory flame API can't do this but who knows, that *may* change ?
                // better to handle it if it *does* occur in the future
                validatePath(fileName, targetFolder, "shaderpacks");
                break;
            case ModPlatform::ResourceType::World:
                worldPath = validatePath(fileName, targetFolder, "saves");
                installWorld(worldPath);
                break;
            case ModPlatform::ResourceType::Unknown:
            /* fallthrough */
            default:
                qDebug() << "Can't Identify" << fileName << "at" << localPath << ", leaving it where it is.";
                break;
        }
    }
    // TODO make this work with other sorts of resource
    auto task = makeShared<ConcurrentTask>("CreateModMetadata", APPLICATION->settings()->get("NumberOfConcurrentTasks").toInt());
    auto results = m_modIdResolver->getResults().files;
    auto folder = FS::PathCombine(m_stagingPath, "minecraft", "mods", ".index");
    for (auto file : results) {
        if (file.targetFolder != "mods" || (file.version.fileName.endsWith(".zip") && !zipMods.contains(file.version.fileName))) {
            continue;
        }
        task->addTask(makeShared<LocalResourceUpdateTask>(folder, file.pack, file.version));
    }
    connect(task.get(), &Task::finished, &loop, &QEventLoop::quit);
    m_processUpdateFileInfoJob = task;
    task->start();
}
