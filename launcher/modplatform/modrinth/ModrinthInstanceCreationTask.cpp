#include "ModrinthInstanceCreationTask.h"
#include <algorithm>
#include "cli/ScopedUserInteraction.h"

#include "Application.h"
#include "SharedResources.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "Json.h"

#include "QObjectPtr.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"

#include "minecraft/mod/Mod.h"
#include "modplatform/EnsureMetadataTask.h"
#include "modplatform/helpers/OverrideUtils.h"
#include "modplatform/pcl/PCLPack.h"

#include "net/ChecksumValidator.h"

#include "net/ApiRequest.h"
#include "modplatform/ModIndex.h"
#include "net/NetJob.h"
#include "settings/INISettingsObject.h"

#include "ui/dialogs/CustomMessageBox.h"
#include "ui/pages/modplatform/OptionalModDialog.h"

#include <QAbstractButton>
#include <QFileInfo>
#include <QHash>
#include <vector>

bool ModrinthCreationTask::abort()
{
    if (!canAbort())
        return false;

    if (m_task)
        m_task->abort();
    return InstanceCreationTask::abort();
}

QList<Task*> ModrinthCreationTask::getSubTasks() const
{
    auto result = InstanceCreationTask::getSubTasks();
    if (m_task)
        result.append(m_task.get());
    return result;
}

bool ModrinthCreationTask::updateInstance()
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

    QString index_path = FS::PathCombine(m_stagingPath, "modrinth.index.json");
    if (!parseManifest(index_path, m_files, true, false))
        return false;

    m_updateManifestLoaded = true;
    auto version_name = inst->getManagedPackVersionName();
    m_root_path = QFileInfo(inst->gameRoot()).fileName();
    auto version_str = !version_name.isEmpty() ? tr(" (version %1)").arg(version_name) : "";

    if (shouldConfirmUpdate()) {
        auto should_update = askIfShouldUpdate(m_parent, version_str);
        if (should_update == ShouldUpdate::SkipUpdating)
            return false;
        if (should_update == ShouldUpdate::Cancel) {
            m_abort = true;
            return false;
        }
    }

    // Remove repeated files, we don't need to download them!
    // The confirmation dialog runs a nested event loop. A store change may
    // have removed the instance, or a launch may have started in the meantime.
    if (!inst || inst->isRunning()) {
        m_abort = true;
        return false;
    }
    QDir old_inst_dir(inst->instanceRoot());

    QString old_index_folder(FS::PathCombine(old_inst_dir.absolutePath(), "mrpack"));

    QString old_index_path(FS::PathCombine(old_index_folder, "modrinth.index.json"));
    QFileInfo old_index_file(old_index_path);
    if (old_index_file.exists()) {
        std::vector<File> old_files;
        if (!parseManifest(old_index_path, old_files, false, false)) return false;

        QDir old_minecraft_dir(inst->gameRoot());
        // Equal content at a different path is a move, not an unchanged file.
        for (auto it = m_files.begin(); it != m_files.end();) {
            auto previous = std::find_if(old_files.begin(), old_files.end(), [&](const File& old) {
                return old.path == it->path && !old.hash.isEmpty() && old.hash == it->hash;
            });
            if (previous == old_files.end()) {
                ++it;
                continue;
            }
            old_files.erase(previous);
            const auto path = old_minecraft_dir.filePath(it->path);
            if (QFileInfo(path).isFile() || QFileInfo(path + ".disabled").isFile())
                it = m_files.erase(it);
            else
                ++it;
        }

        // Some files were removed from the old version, and some will be downloaded in an updated version,
        // so we're fine removing them!
        if (!old_files.empty()) {
            for (auto const& file : old_files) {
                scheduleToDelete(m_parent, old_minecraft_dir, file.path, true);
            }
        }

        // We will remove all the previous overrides, to prevent duplicate files!
        // TODO: Currently 'overrides' will always override the stuff on update. How do we preserve unchanged overrides?
        // FIXME: We may want to do something about disabled mods.
        auto old_overrides = Override::readOverrides("overrides", old_index_folder);
        for (const auto& entry : old_overrides) {
            scheduleToDelete(m_parent, old_minecraft_dir, entry);
        }

        auto old_client_overrides = Override::readOverrides("client-overrides", old_index_folder);
        for (const auto& entry : old_client_overrides) {
            scheduleToDelete(m_parent, old_minecraft_dir, entry);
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

// https://docs.modrinth.com/docs/modpacks/format_definition/
std::unique_ptr<BaseInstance> ModrinthCreationTask::createInstance()
{
    auto channelScope = installScope();
    QEventLoop loop;

    QString parent_folder(FS::PathCombine(m_stagingPath, "mrpack"));

    QString index_path = FS::PathCombine(m_stagingPath, "modrinth.index.json");
    if (!m_updateManifestLoaded && !parseManifest(index_path, m_files, true, true))
        return nullptr;

    // Keep index file in case we need it some other time (like when changing versions)
    QString new_index_place(FS::PathCombine(parent_folder, "modrinth.index.json"));
    FS::ensureFilePathExists(new_index_place);
    FS::move(index_path, new_index_place);

    auto mcPath = FS::PathCombine(m_stagingPath, m_root_path);

    auto override_path = FS::PathCombine(m_stagingPath, "overrides");
    if (QFile::exists(override_path)) {
        // Create a list of overrides in "overrides.txt" inside mrpack/
        Override::createOverrides("overrides", parent_folder, override_path);

        // Apply the overrides
        if (!FS::move(override_path, mcPath)) {
            setError(tr("Could not rename the overrides folder:\n") + "overrides");
            return nullptr;
        }
    }

    // Do client overrides
    auto client_override_path = FS::PathCombine(m_stagingPath, "client-overrides");
    if (QFile::exists(client_override_path)) {
        // Create a list of overrides in "client-overrides.txt" inside mrpack/
        Override::createOverrides("client-overrides", parent_folder, client_override_path);

        // Apply the overrides
        if (!FS::overrideFolder(mcPath, client_override_path)) {
            setError(tr("Could not rename the client overrides folder:\n") + "client overrides");
            return nullptr;
        }
    }

    QString configPath = FS::PathCombine(m_stagingPath, "instance.cfg");
    auto instanceSettings = std::make_unique<INISettingsObject>(configPath);
    auto instance = std::make_unique<MinecraftInstance>(m_globalSettings, std::move(instanceSettings), m_stagingPath);

    auto components = instance->getPackProfile();
    components->buildingFromScratch();
    components->setComponentVersion("net.minecraft", m_minecraft_version, true);

    if (!m_fabric_version.isEmpty())
        components->setComponentVersion("net.fabricmc.fabric-loader", m_fabric_version);
    if (!m_quilt_version.isEmpty())
        components->setComponentVersion("org.quiltmc.quilt-loader", m_quilt_version);
    if (!m_forge_version.isEmpty())
        components->setComponentVersion("net.minecraftforge", m_forge_version);
    if (!m_neoForge_version.isEmpty())
        components->setComponentVersion("net.neoforged", m_neoForge_version);

    if (m_instIcon != "default") {
        instance->setIconKey(m_instIcon);
    } else {
        instance->setIconKey("modrinth");
    }

    // Don't add managed info to packs without an ID (most likely imported from ZIP)
    if (!m_managed_id.isEmpty())
        instance->setManagedPack("modrinth", m_managed_id, m_managed_name, m_managed_version_id,
                                 version().isEmpty() ? m_managed_version_id : version());
    else
        instance->setManagedPack("modrinth", "", m_managed_name, "", m_managed_version_id);

    instance->setName(name());

    auto downloadMods = makeShared<NetJob>(tr("Mod Download Modrinth"), APPLICATION->network());
    using Loader = ModPlatform::ModLoaderType;
    QString loader;
    if (!m_neoForge_version.isEmpty())
        loader = ModPlatform::getModLoaderAsString(Loader::NeoForge);
    else if (!m_forge_version.isEmpty())
        loader = ModPlatform::getModLoaderAsString(Loader::Forge);
    else if (!m_quilt_version.isEmpty())
        loader = ModPlatform::getModLoaderAsString(Loader::Quilt);
    else if (!m_fabric_version.isEmpty())
        loader = ModPlatform::getModLoaderAsString(Loader::Fabric);
    const Net::ModrinthDownloadMeta meta{ .reason = shouldOverride() ? "update" : "modpack",
                                          .gameVersion = m_minecraft_version,
                                          .loader = loader,
                                          .dependentOn = m_managed_id.isEmpty() ? QString{} : m_managed_version_id };

    auto root_modpack_path = FS::PathCombine(m_stagingPath, m_root_path);
    auto root_modpack_url = QUrl::fromLocalFile(root_modpack_path);
    // TODO make this work with other sorts of resource
    QHash<QString, Resource*> resources;
    for (auto& file : m_files) {
        auto fileName = file.path;
        fileName = FS::RemoveInvalidPathChars(fileName);
        auto file_path = FS::PathCombine(root_modpack_path, fileName);
        if (!root_modpack_url.isParentOf(QUrl::fromLocalFile(file_path))) {
            // This means we somehow got out of the root folder, so abort here to prevent exploits
            setError(tr("One of the files has a path that leads to an arbitrary location (%1). This is a security risk and isn't allowed.")
                         .arg(fileName));
            return nullptr;
        }
        if (fileName.startsWith("mods/")) {
            auto mod = new Mod(file_path);
            ModDetails d;
            d.mod_id = file_path;
            mod->setDetails(d);
            resources[file.hash.toHex()] = mod;
        }
        if (file.downloads.empty()) {
            setError(tr("The file '%1' is missing a download link. This is invalid in the pack format.").arg(fileName));
            return nullptr;
        }
        qDebug() << "Will try to download" << file.downloads.front() << "to" << file_path;
        auto dl = Net::ApiRequest::makeFile(file.downloads.first(), file_path, Net::Request::Option::NoOptions, meta);
        dl->setFallbackUrls(file.downloads.mid(1));
        dl->setExpectedIntegrity("sha512", QString::fromLatin1(file.hash.toHex()), file.fileSize);
        if (!SharedResources::restoreOrTrack(dl.get(), file_path, QString::fromLatin1(file.hash.toHex())))
            downloadMods->addNetAction(dl);
    }

    connect(downloadMods.get(), &NetJob::finished, &loop, &QEventLoop::quit);
    connect(downloadMods.get(), &NetJob::progress, [this](qint64 current, qint64 total) {
        setDetails(tr("%1 out of %2 complete").arg(current).arg(total));
        setProgress(current, total);
    });
    connect(downloadMods.get(), &Task::transferRate, this, &Task::setTransferRate);
    connect(downloadMods.get(), &NetJob::stepProgress, this, &ModrinthCreationTask::propagateStepProgress);

    setStatus(tr("Downloading mods..."));
    m_task = downloadMods;
    downloadMods->start();

    if (!downloadMods->isFinished())
        loop.exec();

    if (!downloadMods->wasSuccessful()) {
        if (downloadMods->getState() == Task::State::AbortedByUser)
            m_abort = true;
        else
            setError(downloadMods->failReason());
        for (auto resource : resources) {
            delete resource;
        }
        return nullptr;
    }

    QEventLoop ensureMetaLoop;
    QDir folder = FS::PathCombine(instance->modsRoot(), ".index");
    auto ensureMetadataTask = makeShared<EnsureMetadataTask>(resources, folder, ModPlatform::ResourceProvider::MODRINTH);
    ensureMetadataTask->setUpdateLock(true);
    connect(ensureMetadataTask.get(), &Task::finished, &ensureMetaLoop, &QEventLoop::quit);
    connect(ensureMetadataTask.get(), &Task::progress, [this](qint64 current, qint64 total) {
        setDetails(tr("%1 out of %2 complete").arg(current).arg(total));
        setProgress(current, total);
    });
    connect(ensureMetadataTask.get(), &Task::transferRate, this, &Task::setTransferRate);
    connect(ensureMetadataTask.get(), &Task::stepProgress, this, &ModrinthCreationTask::propagateStepProgress);

    m_task = ensureMetadataTask;
    ensureMetadataTask->start();

    // An empty resource list can finish synchronously inside start().
    if (!ensureMetadataTask->isFinished())
        ensureMetaLoop.exec();
    for (auto resource : resources) {
        delete resource;
    }
    resources.clear();

    if (!ensureMetadataTask->wasSuccessful()) {
        if (ensureMetadataTask->getState() == Task::State::AbortedByUser)
            m_abort = true;
        else
            setError(ensureMetadataTask->failReason());
        return nullptr;
    }
    {
        const auto pclConversion = PCL::convertInstanceConfig(*instance);
        m_pclPackDetected = pclConversion.found;
        if (pclConversion.found && !pclConversion.error.isEmpty())
            qWarning() << "PCL instance settings conversion was incomplete:" << pclConversion.error;
        instance->saveNow();
    }

    // Update information of the already installed instance, if any.
    if (shouldOverride()) {
        setAbortable(false);
        auto* inst = updateTarget();
        if (!inst)
            return nullptr;

        // Only change the name if it didn't use a custom name, so that the previous custom name
        // is preserved, but if we're using the original one, we update the version string.
        // NOTE: This needs to come before the copyManagedPack call!
        if (inst->name().contains(inst->getManagedPackVersionName()) && inst->name() != instance->name()) {
            if (askForChangingInstanceName(m_parent, inst->name(), instance->name()) == InstanceNameChange::ShouldChange)
                m_update->replacementName = instance->name();
        }

    }

    return instance;
}

bool ModrinthCreationTask::parseManifest(const QString& index_path,
                                         std::vector<File>& files,
                                         bool set_internal_data,
                                         bool show_optional_dialog)
{
    auto channelScope = installScope();
    try {
        auto doc = Json::requireDocument(index_path);
        auto obj = Json::requireObject(doc, "modrinth.index.json");
        int formatVersion = Json::requireInteger(obj, "formatVersion", "modrinth.index.json");
        if (formatVersion == 1) {
            auto game = Json::requireString(obj, "game", "modrinth.index.json");
            if (game != "minecraft") {
                throw JSONValidationError("Unknown game: " + game);
            }

            if (set_internal_data) {
                if (m_managed_version_id.isEmpty())
                    m_managed_version_id = obj["versionId"].toString();
                m_managed_name = obj["name"].toString();
            }

            const auto jsonFiles = Json::requireIsArrayOf<QJsonObject>(obj, "files", "modrinth.index.json");
            if (!jsonFiles)
                throw Json::JsonException(jsonFiles.error());
            std::vector<File> optionalFiles;
            for (const auto& modInfo : *jsonFiles) {
                File file;
                file.path = Json::requireString(modInfo, "path").replace("\\", "/");

                auto env = modInfo["env"].toObject();
                // 'env' field is optional
                if (!env.isEmpty()) {
                    QString support = env["client"].toString("unsupported");
                    if (support == "unsupported") {
                        continue;
                    } else if (support == "optional") {
                        file.required = false;
                    }
                }

                QJsonObject hashes = Json::requireObject(modInfo, "hashes");
                file.hash = QByteArray::fromHex(Json::requireString(hashes, "sha512").toLatin1());
                file.fileSize = modInfo.value("fileSize").toInteger(-1);
                file.hashAlgorithm = QCryptographicHash::Sha512;

                // Do not use requireUrl, which uses StrictMode, instead use QUrl's default TolerantMode
                // (as Modrinth seems to incorrectly handle spaces)

                auto download_arr = modInfo["downloads"].toArray();
                for (auto download : download_arr) {
                    qWarning() << download.toString();
                    bool is_last = download.toString() == download_arr.last().toString();

                    auto download_url = QUrl(download.toString());

                    if (!download_url.isValid()) {
                        qDebug()
                            << QString("Download URL (%1) for %2 is not a correctly formatted URL").arg(download_url.toString(), file.path);
                        if (is_last && file.downloads.isEmpty())
                            throw JSONValidationError(tr("Download URL for %1 is not a correctly formatted URL").arg(file.path));
                    } else {
                        file.downloads.push_back(download_url);
                    }
                }

                (file.required ? files : optionalFiles).push_back(file);
            }

            if (!optionalFiles.empty()) {
                if (show_optional_dialog && APPLICATION->isHeadless() && activeUserInteraction) {
                    for (auto file : optionalFiles) {
                        const auto choice = activeUserInteraction->select(tr("Enable optional file %1?").arg(file.path), QJsonArray{ "Enable", "Disable", "Cancel import" });
                        if (!choice || *choice == 2) { emitAborted(); return false; }
                        if (*choice == 0) file.required = true;
                        else file.path += ".disabled";
                        files.push_back(file);
                    }
                } else if (show_optional_dialog && !APPLICATION->isHeadless()) {
                    QStringList oFiles;
                    for (auto file : optionalFiles)
                        oFiles.push_back(file.path);
                    OptionalModDialog optionalModDialog(m_parent, oFiles);
                    if (optionalModDialog.exec() == QDialog::Rejected) {
                        emitAborted();
                        return false;
                    }

                    auto selectedMods = optionalModDialog.getResult();
                    for (auto file : optionalFiles) {
                        if (selectedMods.contains(file.path)) {
                            file.required = true;
                        } else {
                            file.path += ".disabled";
                        }
                        files.push_back(file);
                    }
                } else {
                    for (auto file : optionalFiles) {
                        file.path += ".disabled";
                        files.push_back(file);
                    }
                }
            }
            if (set_internal_data) {
                auto dependencies = Json::requireObject(obj, "dependencies", "modrinth.index.json");
                for (auto it = dependencies.begin(), end = dependencies.end(); it != end; ++it) {
                    QString name = it.key();
                    if (name == "minecraft") {
                        m_minecraft_version = Json::requireString(*it, "Minecraft version");
                    } else if (name == "fabric-loader") {
                        m_fabric_version = Json::requireString(*it, "Fabric Loader version");
                    } else if (name == "quilt-loader") {
                        m_quilt_version = Json::requireString(*it, "Quilt Loader version");
                    } else if (name == "forge") {
                        m_forge_version = Json::requireString(*it, "Forge version");
                    } else if (name == "neoforge") {
                        m_neoForge_version = Json::requireString(*it, "NeoForge version");
                    } else {
                        throw JSONValidationError("Unknown dependency type: " + name);
                    }
                }
            }
        } else {
            throw JSONValidationError(QStringLiteral("Unknown format version: %s").arg(formatVersion));
        }

    } catch (const JSONValidationError& e) {
        setError(tr("Could not understand pack index:\n") + e.cause());
        return false;
    }

    return true;
}
