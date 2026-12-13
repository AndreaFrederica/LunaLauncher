// SPDX-License-Identifier: MPL-2.0

#include "api/ApiTypes.h"
#include "api/InstanceCollaboration.h"
#include "api/LauncherApi.h"
#include "api/LauncherApiCore.h"
#include "api/LauncherApiObjects.h"
#include "api/LauncherApiSupport.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUuid>
#include <QtConcurrentRun>
#include <functional>
#include <utility>

#include "Application.h"
#include "BaseInstance.h"
#include "ExternalInstanceProvenance.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "InstanceStore.h"
#include "settings/INISettingsObject.h"
#include "LauncherResources.h"
#include "SyncProfile.h"
#include "VanillaCompatibleProvider.h"
#include "VanillaConversionTask.h"
#include "VanillaInstance.h"
#include "cli/UserInteraction.h"
#include "meta/Index.h"
#include "meta/Version.h"
#include "minecraft/OneSixVersionFormat.h"

QJsonObject LauncherApiModel::storeStatusFields(const InstanceStore& store, bool exists)
{
    QJsonObject status{ { "id", store.id },
                        { "name", store.name },
                        { "path", store.path },
                        { "exists", exists },
                        { "format", store.isVanillaCompatible() ? QStringLiteral("vanilla-compatible") : QStringLiteral("prism") },
                        { "origin", store.origin == InstanceStoreOrigin::PortableDerived ? QStringLiteral("portable-derived") : QStringLiteral("user") },
                        { "enabled", store.enabled },
                        { "writable", store.writable },
                        { "defaultForNewInstances", store.defaultForNewInstances },
                        { "autoEnableWhenPortable", store.autoEnableWhenPortable } };
    if (store.isPrism()) {
        const auto& context = store.context;
        status.insert("dataRoot", context.dataRoot);
        status.insert("configPath", context.configPath);
        status.insert("instancesRoot", context.instancesRoot);
        status.insert("iconsRoot", context.iconsRoot);
        status.insert("javaRoot", context.javaRoot);
        status.insert("librariesRoot", context.librariesRoot);
        status.insert("assetsRoot", context.assetsRoot);
        status.insert("metadataRoot", context.metadataRoot);
    }
    return status;
}

namespace {
using LauncherApiModel::InstanceObject;
using ApiResult::failure;
using ApiResult::success;

QString tr(const char* message)
{
    return QCoreApplication::translate("OperationService", message);
}

using ApiSchema::stringProperty;
using ApiSchema::boolProperty;
using ApiSchema::objectSchema;

QJsonObject lunaChangesFor(const VanillaInstanceDescriptor& descriptor)
{
    QJsonArray actions;
    if (descriptor.lunaSettingsManaged)
        actions.append(QStringLiteral("settings"));
    if (descriptor.lunaLoaderManaged)
        actions.append(QStringLiteral("loader"));
    return QJsonObject{
        { "actions", actions },
        { "substantial", descriptor.lunaLoaderManaged },
        { "loaderType", descriptor.loaderType },
        { "loaderVersion", descriptor.loaderVersionOverride.isEmpty() ? descriptor.loaderVersion : descriptor.loaderVersionOverride },
        { "loaderEnabled", descriptor.loaderEnabled },
    };
}

// Value-only file jobs keep the synchronous API result contract without
// blocking event processing. Do not signal cancellation during a file commit.
class StoreFileTask final : public Task {
   public:
    using Work = std::function<QJsonObject()>;
    explicit StoreFileTask(Work work) : m_work(std::move(work)) {}
    ~StoreFileTask() override { m_watcher.waitForFinished(); }
    const QJsonObject& result() const { return m_result; }

   private:
    void executeTask() override
    {
        connect(&m_watcher, &QFutureWatcher<QJsonObject>::finished, this, [this] {
            m_result = m_watcher.result();
            if (m_result.value("ok").toBool())
                emitSucceeded();
            else
                emitFailed(m_result.value("error").toString());
        });
        m_watcher.setFuture(QtConcurrent::run(std::move(m_work)));
    }
    Work m_work;
    QFutureWatcher<QJsonObject> m_watcher;
    QJsonObject m_result;
};

QJsonObject fileWork(LauncherApi& api, UserInteraction& interaction, const QString& name, StoreFileTask::Work work)
{
    StoreFileTask task(std::move(work));
    task.setObjectName(name);
    QString error;
    if (!ApiSupport::wait(api, &task, interaction, error) && task.result().isEmpty())
        return failure(error);
    return task.result();
}

// Store scans run off-thread and may also discover instances not yet loaded.
QHash<QString, QString> vanillaReferences()
{
    QHash<QString, QString> references;
    auto* list = APPLICATION->instances();
    for (int i = 0; i < list->count(); ++i) {
        if (const auto* instance = dynamic_cast<const VanillaInstance*>(list->at(i)))
            references.insert(instance->id(), InstanceObject::referenceFor(instance));
    }
    return references;
}

// Mirror Application::instanceStoresStatus's compact scan on a registry snapshot.
QJsonObject storeStatus(const QList<InstanceStore>& stores, const QHash<QString, QString>& references)
{
    QJsonArray result;
    for (const auto& store : stores) {
        const bool exists = QFileInfo(store.path).isDir();
        auto status = LauncherApiModel::storeStatusFields(store, exists);
        if (!exists) {
            status.insert(QStringLiteral("instanceCount"), -1);
            status.insert(QStringLiteral("scanState"), QStringLiteral("missing"));
        } else if (!store.enabled) {
            status.insert(QStringLiteral("instanceCount"), -1);
            status.insert(QStringLiteral("scanState"), QStringLiteral("disabled"));
        } else if (store.isVanillaCompatible()) {
            QJsonArray foreignInstances;
            for (const auto& instance : VanillaCompatibleProvider::scan(store.id, store.path)) {
                foreignInstances.append(QJsonObject{ { "id", instance.stableId },
                                                     { "reference", references.value(instance.stableId, instance.stableId) },
                                                     { "name", instance.name },
                                                     { "root", instance.root },
                                                     { "dialect", instance.dialect },
                                                     { "provenance", instance.provenance.toJson() },
                                                     { "versionId", instance.versionId },
                                                     { "gameRoot", instance.layout.gameRoot },
                                                     { "isolated", instance.layout.isolated },
                                                     { "writable", instance.writable } });
            }
            status.insert(QStringLiteral("instances"), foreignInstances);
            status.insert(QStringLiteral("instanceCount"), foreignInstances.size());
            status.insert(QStringLiteral("scanState"), QStringLiteral("ready"));
        } else {
            int instanceCount = 0;
            QDirIterator iterator(store.path, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDirIterator::NoIteratorFlags);
            while (iterator.hasNext()) {
                const auto instanceRoot = iterator.next();
                if (QFileInfo::exists(QDir(instanceRoot).filePath(QStringLiteral("instance.cfg"))))
                    ++instanceCount;
            }
            status.insert(QStringLiteral("instanceCount"), instanceCount);
            status.insert(QStringLiteral("scanState"), QStringLiteral("ready"));
        }
        result.append(status);
    }
    return success(QJsonObject{ { "stores", result } });
}

QJsonObject listStores(LauncherApi& api, UserInteraction& interaction)
{
    const auto* registry = APPLICATION->instanceStores();
    const auto stores = registry ? registry->stores() : QList<InstanceStore>{};
    return fileWork(api, interaction, "instance-store.list", [stores, refs = vanillaReferences()] { return storeStatus(stores, refs); });
}

QJsonObject upsertStore(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    QString error;
    if (!APPLICATION->addOrUpdateInstanceStore(parameters, &error))
        return failure(error, 2);
    return listStores(api, interaction);
}

QJsonObject removeStore(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    QString error;
    if (!APPLICATION->removeInstanceStore(parameters.value("id").toString(), &error))
        return failure(error, 2);
    return listStores(api, interaction);
}

QJsonObject transfer(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    const auto requested = parameters.value("instance").toString();
    const auto targetStoreId = parameters.value("targetStoreId").toString();
    const auto mode = parameters.value("mode").toString("copy").toLower();
    if ((parameters.contains("mode") && !parameters.value("mode").isString()) || (mode != "copy" && mode != "move"))
        return failure(tr("Store transfer mode must be copy or move."), 2);
    auto* instance = InstanceObject::resolve(requested).get();
    auto* targetStore = APPLICATION->instanceStores()->find(targetStoreId);
    if (!instance || !targetStore)
        return failure(tr("The instance or target store does not exist."), 2);
    if (!targetStore->isPrism() || !targetStore->enabled || !targetStore->writable)
        return failure(tr("The target store is not a writable Prism store."), 2);
    if (instance->isRunning())
        return failure(tr("Stop the instance before transferring it."), 2);
    const auto source = QFileInfo(instance->instanceRoot()).canonicalFilePath();
    if (!QFileInfo::exists(QDir(source).filePath(QStringLiteral("instance.cfg"))))
        return failure(tr("Only Prism instances can use direct Store transfer; convert the external instance first."), 2);
    const auto destination = QFileInfo(QDir(targetStore->path).filePath(QFileInfo(source).fileName())).absoluteFilePath();
    if (source.isEmpty() || destination.isEmpty() || QFileInfo(source).canonicalFilePath() == QFileInfo(destination).canonicalFilePath() ||
        QFileInfo::exists(destination))
        return failure(tr("The destination already exists or is invalid."), 2);
    if (!QDir().mkpath(targetStore->path))
        return failure(tr("Could not create the target store."), 2);
    // Do not let recursive copying enumerate its own staging directory.
    const auto targetRoot = QFileInfo(targetStore->path).canonicalFilePath();
    const auto relative = QDir(source).relativeFilePath(targetRoot);
    if (targetRoot.isEmpty() || (QDir::isRelativePath(relative) && relative != ".." && !relative.startsWith("../")))
        return failure(tr("The destination already exists or is invalid."), 2);
    // Keep instance.cfg one level below the store scanner until commit.
    QTemporaryDir temporary(QDir(targetRoot).filePath(QStringLiteral(".transfer-XXXXXX")));
    if (!temporary.isValid())
        return failure(tr("Could not create the target store."), 2);
    const auto staging = temporary.filePath("payload");
    const auto sourceId = instance->id();
    const auto sourceReference = InstanceObject::referenceFor(instance);
    const QPointer<BaseInstance> original(instance);
    const auto copyFiles = [source, staging] {
        FS::copy copier(source, staging);
        copier.overwrite(false);
        if (!copier()) {
            FS::deletePath(staging);
            return failure(tr("Could not copy the instance to the target store."), 2);
        }
        return success(QJsonObject{});
    };
    // A move deletes the source. Without an exclusive model lock, pumping a
    // nested event loop could allow edits or a launch between copy and delete.
    const bool move = mode == "move";
    const auto copied = move ? copyFiles() : fileWork(api, interaction, "instance.store-transfer", copyFiles);
    if (!copied.value("ok").toBool())
        return copied;
    // A background copy may outlive either original model entry.
    const auto* currentStore = APPLICATION->instanceStores()->find(targetStoreId);
    if (!original || original.data() != APPLICATION->instances()->getInstanceByIdOrUuid(sourceReference) || original->isRunning() ||
        QFileInfo(original->instanceRoot()).canonicalFilePath() != source || !currentStore || !currentStore->isPrism() ||
        !currentStore->enabled || !currentStore->writable || QFileInfo(currentStore->path).canonicalFilePath() != targetRoot ||
        QFileInfo(destination).absoluteDir().canonicalPath() != targetRoot || !QFileInfo(QDir(staging).filePath("instance.cfg")).isFile()) {
        FS::deletePath(staging);
        return failure(tr("The instance or target store changed during transfer."), 2);
    }
    INISettingsObject stagedConfig(QDir(staging).filePath("instance.cfg"));
    if (!move) {
        if (!stagedConfig.resetCopiedIdentity())
            return failure(tr("Could not write the new instance identity."), 2);
    } else if (!original->uuid().isEmpty()) {
        // Reject an externally replaced configuration before deleting the source.
        const auto stored = stagedConfig.instanceUuid();
        if (stored.compare(original->uuid(), Qt::CaseInsensitive) != 0 &&
            QUuid::fromString(stored).toString(QUuid::Id128) != original->uuid())
            return failure(tr("The instance identity changed during transfer."), 2);
    }
    if (!QDir().rename(staging, destination)) {
        FS::deletePath(staging);
        return failure(tr("Could not commit the transferred instance."), 2);
    }
    if (move && !FS::deletePath(source))
        return failure(tr("The instance was copied, but the source could not be removed."), 2);
    auto* list = APPLICATION->instances();
    const auto group = list->getInstanceGroup(sourceId);
    if (move) list->setInstanceGroup(sourceId, {});
    list->loadList();
    // A second store with the same folder name can change either legacy ID.
    // Do not reuse model pointers across reload or guess IDs from directory names.
    QJsonObject result{ { "source", source }, { "destination", destination }, { "mode", mode },
                        { "sourceInstance", sourceId }, { "sourceInstanceReference", sourceReference } };
    const auto destinationRoot = QFileInfo(destination).canonicalFilePath();
    for (int i = 0; !destinationRoot.isEmpty() && i < list->count(); ++i) {
        const auto* transferred = list->at(i);
        if (QFileInfo(transferred->instanceRoot()).canonicalFilePath() != destinationRoot)
            continue;
        list->setInstanceGroup(transferred->id(), group);
        result.insert("instance", transferred->id());
        result.insert("instanceReference", InstanceObject::referenceFor(transferred));
        result.insert("targetInstanceReference", InstanceObject::referenceFor(transferred));
        return success(InstanceObject::withIdentity(transferred, std::move(result)));
    }
    return success(result);
}

QJsonObject vanillaInstances(const QList<InstanceStore>& stores, const QString& storeId, const QHash<QString, QString>& references)
{
    QJsonArray instances;
    for (const auto& store : stores) {
        if (!store.enabled || !store.isVanillaCompatible() || (!storeId.isEmpty() && store.id != storeId))
            continue;
        for (const auto& instance : VanillaCompatibleProvider::scan(store.id, store.path))
            instances.append(QJsonObject{ { "id", instance.stableId },
                                          { "reference", references.value(instance.stableId, instance.stableId) },
                                          { "storeId", instance.storeId },
                                          { "name", instance.name },
                                          { "root", instance.root },
                                          { "dialect", instance.dialect },
                                          { "provenance", instance.provenance.toJson() },
                                          { "lunaChanges", lunaChangesFor(instance) },
                                          { "versionId", instance.versionId },
                                          { "profileVersionId", instance.profileVersionId },
                                          { "minecraftVersion", instance.minecraftVersion },
                                          { "loaderType", instance.loaderType },
                                          { "loaderVersion", instance.loaderVersion },
                                          { "gameRoot", instance.layout.gameRoot },
                                          { "isolated", instance.layout.isolated },
                                          { "writable", instance.writable } });
    }
    return success(QJsonObject{ { "instances", instances } });
}

QJsonObject provenance(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto* instance = InstanceObject::resolve(reference).get();
    const auto* vanilla = dynamic_cast<const VanillaInstance*>(instance);
    if (!vanilla)
        return failure(tr("The selected instance is not a vanilla-compatible external instance."), 2);
    return success(QJsonObject{ { "instance", vanilla->id() },
                                { "instanceReference", InstanceObject::referenceFor(vanilla) },
                                { "root", vanilla->instanceRoot() },
                                { "provenance", vanilla->descriptor().provenance.toJson() },
                                { "lunaChanges", lunaChangesFor(vanilla->descriptor()) } });
}

QJsonObject recognizers()
{
    QJsonArray recognizers;
    for (const auto& recognizer : ExternalLauncherRecognizerRegistry::instance().recognizers())
        recognizers.append(QJsonObject{ { "id", recognizer.id },
                                        { "displayName", recognizer.displayName },
                                        { "builtIn", recognizer.builtIn },
                                        { "iconId", recognizer.iconId },
                                        { "priority", recognizer.priority } });
    return success(QJsonObject{ { "recognizers", recognizers } });
}

QJsonObject icon(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    const auto id = parameters.value("id").toString().trimmed();
    static const QRegularExpression validId(QStringLiteral("^[A-Za-z0-9._-]{1,80}$"));
    if (!validId.match(id).hasMatch())
        return failure(tr("Invalid recognizer ID."), 2);
    auto iconId = id;
    for (const auto& recognizer : ExternalLauncherRecognizerRegistry::instance().recognizers())
        if (recognizer.id.compare(id, Qt::CaseInsensitive) == 0 && validId.match(recognizer.iconId).hasMatch())
            iconId = recognizer.iconId;
    const auto directories = LauncherResources::searchPaths(QStringLiteral("external-launchers/%1").arg(iconId));
    return fileWork(api, interaction, "external-launchers.icon", [id, directories] {
        for (const auto& directory : directories) {
            QFile file(QDir(directory).filePath(QStringLiteral("icon.png")));
            if (!file.open(QIODevice::ReadOnly) || file.size() > 512 * 1024)
                continue;
            return success(
                QJsonObject{ { "id", id },
                             { "mime", "image/png" },
                             { "dataUrl", QStringLiteral("data:image/png;base64,") + QString::fromLatin1(file.readAll().toBase64()) } });
        }
        return failure(tr("Recognizer icon not found: %1").arg(id), 2);
    });
}

QJsonObject convert(LauncherApi& api, UserInteraction& interaction, VanillaConversionTask::Work work, const QString& blocked)
{
    VanillaConversionTask task(std::move(work));
    QString error;
    if (!ApiSupport::wait(api, &task, interaction, error)) {
        if (task.getState() == Task::State::AbortedByUser)
            return failure(error);
        return failure(task.report().error.isEmpty() ? blocked : task.report().error, 2);
    }
    return success(task.report().toJson());
}

QJsonObject importInstance(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    // Default construction reads KeepImportedClientFilename from launcher settings.
    VanillaImportOptions options;
    options.name = parameters.value("name").toString();
    options.group = parameters.value("group").toString();
    options.copyGameContent = parameters.value("copyGameContent").toBool(true);
    auto target = parameters.value("target").toString();
    const auto storeId = parameters.value("targetStoreId").toString().trimmed();
    if (!storeId.isEmpty()) {
        const auto* store = APPLICATION->instanceStores()->find(storeId);
        if (!store || !store->isPrism() || !store->enabled || !store->writable)
            return failure(tr("The selected target store is not an enabled writable Prism store."), 2);
        const auto instanceName = options.name.isEmpty() ? QFileInfo(parameters.value("source").toString()).fileName() : options.name;
        target = QDir(store->path).filePath(FS::DirNameFromString(instanceName, store->path));
    }
    if (target.isEmpty()) {
        const auto* store = APPLICATION->instanceStores()->defaultStore();
        if (!store)
            return failure(tr("No writable Prism Store is configured for the conversion."), 2);
        const auto instanceName = options.name.isEmpty() ? QFileInfo(parameters.value("source").toString()).fileName() : options.name;
        target = QDir(store->path).filePath(FS::DirNameFromString(instanceName, store->path));
    }
    const auto source = parameters.value("source").toString();
    return convert(
        api, interaction,
        [source, target, options](const VanillaConversionFeedback& feedback) mutable {
            options.feedback = feedback;
            return VanillaConverter::importToPrism(source, target, options);
        },
        QObject::tr("Vanilla import was blocked."));
}

QJsonObject exportInstance(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    VanillaExportOptions options;
    options.versionId = parameters.value("versionId").toString();
    options.versionJson = parameters.value("versionJson").toObject();
    options.dialect = parameters.value("dialect").toString();
    options.name = parameters.value("name").toString();
    options.group = parameters.value("group").toString();
    options.extensionFields = parameters.value("extensionFields").toObject();
    options.copyGameContent = parameters.value("copyGameContent").toBool(true);
    const auto source = parameters.value("source").toString();
    const auto target = parameters.value("target").toString();
    return convert(
        api, interaction,
        [source, target, options](const VanillaConversionFeedback& feedback) mutable {
            options.feedback = feedback;
            return VanillaConverter::exportToVanilla(source, target, options);
        },
        QObject::tr("Vanilla export was blocked."));
}

QJsonObject installLoader(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    VanillaLoaderInstallOptions options;
    options.versionId = parameters.value("versionId").toString();
    options.loaderId = VanillaCompatibleProvider::loaderUidForType(parameters.value("loaderId").toString());
    options.loaderVersion = parameters.value("loaderVersion").toString();
    options.versionJson = parameters.value("versionJson").toObject();
    options.clientJar = parameters.value("clientJar").toString();
    if (options.loaderId.isEmpty())
        return failure(tr("Unsupported standard loader: %1").arg(parameters.value("loaderId").toString()), 2);
    if (options.versionJson.isEmpty()) {
        interaction.status(tr("Loading %1 version %2...").arg(options.loaderId, options.loaderVersion));
        QString metadataError;
        const auto index = APPLICATION->metadataIndex();
        const auto loadTask = index->loadVersion(options.loaderId, options.loaderVersion);
        if (!ApiSupport::wait(api, loadTask.get(), interaction, metadataError))
            return failure(metadataError);
        const auto loaderVersion = index->get(options.loaderId, options.loaderVersion);
        if (!loaderVersion || !loaderVersion->isLoaded() || !loaderVersion->data())
            return failure(tr("Loader version not found: %1:%2").arg(options.loaderId, options.loaderVersion), 2);
        options.versionJson = OneSixVersionFormat::versionFileToJson(loaderVersion->data()).object();
    }
    const auto target = parameters.value("target").toString();
    return fileWork(api, interaction, "vanilla.loader.install", [target, options] {
        const auto report = VanillaConverter::installLoader(target, options);
        return report.succeeded
                   ? success(report.toJson())
                   : failure(report.error.isEmpty() ? QObject::tr("Vanilla loader installation was blocked.") : report.error, 2);
    });
}

// Persisted endpoints are IDs, not display names. Do not rebind an offline
// instance to a similarly named one, or fall back from a stale UUID to its old ID.
void refreshBindings(SyncProfile& profile)
{
    const auto refresh = [](QString& key, QString& legacyId) {
        if (const auto* instance = APPLICATION->instances()->getInstanceByIdOrUuid(key)) {
            legacyId = instance->id();
            key = InstanceObject::referenceFor(instance);
        }
    };
    refresh(profile.clientInstanceId, profile.legacyClientId);
    refresh(profile.serverInstanceId, profile.legacyServerId);
    if (profile.legacyServerIds.size() != profile.serverInstanceIds.size())
        profile.legacyServerIds = profile.serverInstanceIds;
    for (qsizetype i = 0; i < profile.serverInstanceIds.size(); ++i)
        refresh(profile.serverInstanceIds[i], profile.legacyServerIds[i]);
}

QJsonObject saveProfile(LauncherApi& api, UserInteraction& interaction, const QJsonObject& parameters)
{
    QString error;
    auto profile = SyncProfile::fromJson(parameters.value("profile").toObject(), &error);
    if (!error.isEmpty() || profile.id.isEmpty())
        return failure(error, 2);
    refreshBindings(profile);
    return fileWork(api, interaction, "sync.profile.save", [root = APPLICATION->dataRoot(), profile] {
        QString error;
        if (!SyncEngine::saveProfile(root, profile, &error))
            return failure(error, 2);
        return success(QJsonObject{ { "profile", profile.toJson() } });
    });
}

QJsonObject listProfiles(const QString& dataRoot)
{
    QJsonArray profiles;
    const auto directory = QDir(dataRoot).filePath(QStringLiteral("sync-profiles"));
    for (const auto& file : QDir(directory).entryInfoList({ QStringLiteral("*.json") }, QDir::Files | QDir::Readable, QDir::Name)) {
        QString error;
        const auto profile = SyncEngine::loadProfile(dataRoot, file.completeBaseName(), &error);
        if (error.isEmpty() && !profile.id.isEmpty())
            profiles.append(profile.toJson());
    }
    return success(QJsonObject{ { "profiles", profiles } });
}

QJsonObject removeProfile(const QString& dataRoot, const QJsonObject& parameters)
{
    const auto id = parameters.value("id").toString().trimmed();
    if (id.isEmpty() || id.contains('/') || id.contains('\\') || id == "." || id == "..")
        return failure(tr("A valid profile ID is required."), 2);
    const auto path = SyncEngine::profilePath(dataRoot, id);
    if (!QFile::remove(path) && QFileInfo::exists(path))
        return failure(tr("Could not remove sync profile."), 2);
    return success(QJsonObject{ { "id", id }, { "removed", true } });
}

enum class SyncAction { Plan, Apply };

QJsonObject syncProfile(LauncherApi& api, UserInteraction& interaction, SyncAction action, const QJsonObject& parameters)
{
    const auto dataRoot = APPLICATION->dataRoot();
    QString error;
    SyncProfile profile;
    if (parameters.contains("profile"))
        profile = SyncProfile::fromJson(parameters.value("profile").toObject(), &error);
    else
        profile = SyncEngine::loadProfile(dataRoot, parameters.value("id").toString(), &error);
    if (!error.isEmpty() || profile.id.isEmpty())
        return failure(error.isEmpty() ? QObject::tr("A valid sync profile is required.") : error, 2);
    refreshBindings(profile);
    auto clientRoot = parameters.value("clientRoot").toString();
    auto serverRoot = parameters.value("serverRoot").toString();
    auto* clientInstance = APPLICATION->instances()->getInstanceByIdOrUuid(profile.clientInstanceId);
    const auto serverIds = profile.serverInstanceIds.isEmpty() ? QStringList{ profile.serverInstanceId } : profile.serverInstanceIds;
    const bool preview = action == SyncAction::Plan;
    if (clientRoot.isEmpty()) {
        if (!clientInstance)
            return failure(tr("The sync profile references an instance that is not loaded."), 2);
        if (!preview) {
            const auto denied = InstanceCollaboration::requireWritable(clientInstance);
            if (!denied.isEmpty()) return denied;
        }
        clientRoot = clientInstance->gameRoot();
    } else if (!preview) {
        const auto denied = InstanceCollaboration::checkDestination(clientRoot);
        if (!denied.isEmpty()) return denied;
    }

    // Resolve bindings on the launcher thread. Preserve server order and carry
    // updated hashes and merge bases forward across successive applications.
    const bool single = !serverRoot.isEmpty();
    QStringList roots;
    if (single) {
        if (!preview) {
            const auto denied = InstanceCollaboration::checkDestination(serverRoot);
            if (!denied.isEmpty()) return denied;
        }
        roots.append(serverRoot);
    } else {
        for (const auto& serverId : serverIds) {
            const auto* server = APPLICATION->instances()->getInstanceByIdOrUuid(serverId);
            if (!server)
                return failure(tr("The sync profile references an instance that is not loaded: %1").arg(serverId), 2);
            if (!preview) {
                const auto denied = InstanceCollaboration::requireWritable(server);
                if (!denied.isEmpty()) return denied;
            }
            roots.append(server->gameRoot());
        }
    }
    return fileWork(api, interaction, preview ? "sync.profile.plan" : "sync.profile.apply",
                    [profile, dataRoot, clientRoot, roots, single, preview]() mutable {
                        QString error;
                        QJsonArray plans;
                        for (const auto& root : roots) {
                            const auto plan = SyncEngine::plan(profile, clientRoot, root);
                            if (preview) {
                                if (single)
                                    return success(plan.toJson());
                                plans.append(plan.toJson());
                            } else if (!SyncEngine::apply(profile, plan, clientRoot, root, &error)) {
                                return failure(error, 2);
                            }
                        }
                        if (preview)
                            return success(QJsonObject{ { "plans", plans } });
                        if (!SyncEngine::saveProfile(dataRoot, profile, &error))
                            return failure(error, 2);
                        return success(QJsonObject{ { "profile", profile.toJson() }, { "applied", true } });
                    });
}
}  // namespace

void registerLauncherApiStores(LauncherApi& api)
{
    api.registerOperation({ "instance-store.list", "List configured Prism and vanilla-compatible instance stores.", objectSchema({}) },
                          [&api](const QJsonObject&, UserInteraction& interaction) { return listStores(api, interaction); });
    const auto dataRoot = stringProperty("Optional Prism launcher data directory. When supplied, path is the instances directory. "
                                         "Omit to preserve an existing association only if path is unchanged.");
    api.registerOperation(
        { "instance-store.add", "Add an instance store.",
          objectSchema({ { "id", stringProperty("Optional stable store ID.") },
                         { "name", stringProperty("Display name.") },
                         { "path", stringProperty("Store path.") },
                         { "dataRoot", dataRoot },
                         { "format", stringProperty("prism or vanilla-compatible.") },
                         { "enabled", boolProperty("Enable the store.") },
                         { "writable", boolProperty("Allow writes.") },
                         { "defaultForNewInstances", boolProperty("Use as default install target.") },
                         { "autoEnableWhenPortable", boolProperty("Automatically enable the portable-derived store in portable mode.") } },
                       { "path" }) },
        [&api](const QJsonObject& p, UserInteraction& interaction) { return upsertStore(api, interaction, p); });
    api.registerOperation(
        { "instance-store.update", "Update an instance store.",
          objectSchema({ { "id", stringProperty("Stable store ID.") },
                         { "name", stringProperty("Display name.") },
                         { "path", stringProperty("Store path.") },
                         { "dataRoot", dataRoot },
                         { "format", stringProperty("prism or vanilla-compatible.") },
                         { "enabled", boolProperty("Enable the store.") },
                         { "writable", boolProperty("Allow writes.") },
                         { "defaultForNewInstances", boolProperty("Use as default install target.") },
                         { "autoEnableWhenPortable", boolProperty("Automatically enable the portable-derived store in portable mode.") } },
                       { "id", "path" }) },
        [&api](const QJsonObject& p, UserInteraction& interaction) { return upsertStore(api, interaction, p); });
    api.registerOperation({ "instance-store.remove", "Remove an instance store from the registry without deleting its files.",
                            objectSchema({ { "id", stringProperty("Stable store ID.") } }, { "id" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) { return removeStore(api, interaction, p); });
    api.registerOperation({ "instance.store-transfer", "Copy or move a Prism instance to another configured Prism instance store.",
                            objectSchema({ { "instance", stringProperty("Instance ID, uuid:<32hex>, managed name, or display name.") },
                                           { "targetStoreId", stringProperty("Destination Prism store ID.") },
                                           { "mode", stringProperty("copy or move.") } },
                                         { "instance", "targetStoreId" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) { return transfer(api, interaction, p); });
    api.registerOperation({ "vanilla-instance.list", "Scan enabled vanilla-compatible stores for PCL/HMCL/Mojang instances.",
                            objectSchema({ { "storeId", stringProperty("Optional store ID filter.") } }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) {
                              const auto stores = APPLICATION->instanceStores()->stores();
                              const auto storeId = p.value("storeId").toString();
                              return fileWork(api, interaction, "vanilla-instance.list",
                                              [stores, storeId, refs = vanillaReferences()] { return vanillaInstances(stores, storeId, refs); });
                          });
    api.registerOperation({ "vanilla-instance.provenance", "Read every detected launcher/source signature for an external instance.",
                            objectSchema({ { "instance", stringProperty("Loaded instance ID, uuid:<32hex>, managed name, or display name.") } }, { "instance" }) },
                          [](const QJsonObject& p, UserInteraction&) { return provenance(p); });
    api.registerOperation(
        { "external-launchers.list-recognizers", "List built-in and installed launcher provenance recognizers.", objectSchema({}) },
        [](const QJsonObject&, UserInteraction&) { return recognizers(); });
    api.registerOperation({ "external-launchers.icon", "Read a packaged external launcher recognizer icon.",
                            objectSchema({ { "id", stringProperty("Recognizer ID.") } }, { "id" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) { return icon(api, interaction, p); });
    api.registerOperation(
        { "instance.convert.import", "Convert a vanilla-compatible instance into a Prism instance copy.",
          objectSchema({ { "source", stringProperty("Vanilla source directory.") },
                         { "target", stringProperty("New Prism destination directory; optional when targetStoreId is supplied.") },
                         { "targetStoreId", stringProperty("Writable Prism Store ID used to choose the destination.") },
                         { "name", stringProperty("Optional Prism instance name.") },
                         { "group", stringProperty("Optional Prism instance group.") },
                         { "copyGameContent", boolProperty("Copy mods, config, saves, resourcepacks and other game content.") } },
                       { "source" }) },
        [&api](const QJsonObject& p, UserInteraction& interaction) { return importInstance(api, interaction, p); });
    api.registerOperation({ "instance.convert.export",
                            "Convert a Prism instance into a vanilla-compatible instance copy; MMC-only data blocks the operation.",
                            objectSchema({ { "source", stringProperty("Prism source directory.") },
                                           { "target", stringProperty("New vanilla destination directory.") },
                                           { "versionId", stringProperty("Target version ID.") },
                                           { "versionJson", QJsonObject{ { "type", "object" } } },
                                           { "dialect", stringProperty("Optional pcl or hmcl output dialect.") },
                                           { "name", stringProperty("Optional exported instance name.") },
                                           { "group", stringProperty("Optional exported instance group.") },
                                           { "extensionFields", QJsonObject{ { "type", "object" } } },
                                           { "copyGameContent", boolProperty("Copy ordinary game content.") } },
                                         { "source", "target", "versionId" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) { return exportInstance(api, interaction, p); });
    api.registerOperation(
        { "vanilla.loader.install", "Install a standard Fabric, Forge, NeoForge or Quilt profile into a vanilla-compatible directory.",
          objectSchema({ { "target", stringProperty("Vanilla-compatible directory.") },
                         { "versionId", stringProperty("Base Minecraft version ID.") },
                         { "loaderId", stringProperty("Standard loader component ID.") },
                         { "loaderVersion", stringProperty("Loader version.") },
                         { "versionJson", QJsonObject{ { "type", "object" } } },
                         { "clientJar", stringProperty("Optional client jar reference.") } },
                       { "target", "versionId", "loaderId", "loaderVersion" }) },
        [&api](const QJsonObject& p, UserInteraction& interaction) { return installLoader(api, interaction, p); });
    api.registerOperation({ "sync.profile.save", "Save a client/server synchronization profile.",
                            objectSchema({ { "profile", QJsonObject{ { "type", "object" } } } }, { "profile" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) {
                              return saveProfile(api, interaction, p);
                          });
    api.registerOperation({ "sync.profile.list", "List saved client/server synchronization profiles.", objectSchema({}) },
                          [&api](const QJsonObject&, UserInteraction& interaction) {
                              const auto result = fileWork(api, interaction, "sync.profile.list",
                                                           [root = APPLICATION->dataRoot()] { return listProfiles(root); });
                              if (!result.value("ok").toBool())
                                  return result;
                              QJsonArray profiles;
                              for (const auto& item : result.value("data").toObject().value("profiles").toArray()) {
                                  auto profile = SyncProfile::fromJson(item.toObject());
                                  refreshBindings(profile);
                                  profiles.append(profile.toJson());
                              }
                              return success(QJsonObject{ { "profiles", profiles } });
                          });
    api.registerOperation({ "sync.profile.remove", "Remove a saved synchronization profile.",
                            objectSchema({ { "id", stringProperty("Saved profile ID.") } }, { "id" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) {
                              return fileWork(api, interaction, "sync.profile.remove",
                                              [root = APPLICATION->dataRoot(), p] { return removeProfile(root, p); });
                          });
    api.registerOperation(
        { "sync.profile.plan",
          "Generate a client/server synchronization preview with conflict detection. Roots may be omitted when the profile binds loaded "
          "instances.",
          objectSchema({ { "id", stringProperty("Saved sync profile ID.") },
                         { "profile", QJsonObject{ { "type", "object" } } },
                         { "clientRoot", stringProperty("Optional client game root.") },
                         { "serverRoot", stringProperty("Optional server game root.") } },
                       {}) },
        [&api](const QJsonObject& p, UserInteraction& interaction) { return syncProfile(api, interaction, SyncAction::Plan, p); });
    api.registerOperation(
        { "sync.profile.apply", "Apply a conflict-free synchronization plan. Roots may be omitted when the profile binds loaded instances.",
          objectSchema({ { "id", stringProperty("Saved sync profile ID.") },
                         { "profile", QJsonObject{ { "type", "object" } } },
                         { "clientRoot", stringProperty("Optional client game root.") },
                         { "serverRoot", stringProperty("Optional server game root.") } },
                       {}),
          "", true },
        [&api](const QJsonObject& p, UserInteraction& interaction) { return syncProfile(api, interaction, SyncAction::Apply, p); });
}
