// SPDX-License-Identifier: MPL-2.0

#include "api/LauncherApiCore.h"
#include "api/LauncherApiStreams.h"
#include "api/InstanceCollaboration.h"
#include <QScopeGuard>
#include "api/LauncherApi.h"
#include "api/LauncherApiObjects.h"
#include "api/LauncherApiSupport.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <memory>
#include <utility>

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceCopyPrefs.h"
#include "InstanceCopyTask.h"
#include "InstanceList.h"
#include "SyncProfile.h"
#include "VanillaInstance.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/MinecraftLoadAndCheck.h"
#include "minecraft/PackProfile.h"
#include "settings/SettingsObject.h"
#include "tasks/SequentialTask.h"
#include "tasks/Task.h"

namespace {
using LauncherApiModel::InstanceObject;

// list/info have a flat public contract, unlike InstanceObject::snapshot().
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

QPair<QString, QString> nativeLoaderFor(PackProfile* profile)
{
    if (!profile || !profile->ensureLoaded())
        return { QStringLiteral("unknown"), {} };
    for (const auto& entry : { QPair<QString, QString>{ QStringLiteral("top.outlands.outlands"), QStringLiteral("outlands") },
                               QPair<QString, QString>{ QStringLiteral("com.cleanroommc.cleanroom"), QStringLiteral("cleanroom") },
                               QPair<QString, QString>{ QStringLiteral("net.xiaoyu233.fishmodloader"), QStringLiteral("fishmodloader") },
                               QPair<QString, QString>{ QStringLiteral("net.neoforged"), QStringLiteral("neoforge") },
                               QPair<QString, QString>{ QStringLiteral("net.minecraftforge"), QStringLiteral("forge") },
                               QPair<QString, QString>{ QStringLiteral("net.fabricmc.fabric-loader"), QStringLiteral("fabric") },
                               QPair<QString, QString>{ QStringLiteral("org.quiltmc.quilt-loader"), QStringLiteral("quilt") },
                               QPair<QString, QString>{ QStringLiteral("net.legacyfabric"), QStringLiteral("legacy-fabric") },
                               QPair<QString, QString>{ QStringLiteral("com.mumfrey.liteloader"), QStringLiteral("liteloader") } }) {
        const auto component = profile->getComponent(entry.first);
        if (component && component->isEnabled())
            return { entry.second, component->getVersion() };
    }
    return { QStringLiteral("vanilla"), {} };
}

// Display metadata only. Never use this index for launch or component edits.
// Content keys also cover replacements that preserve both size and mtime.
class HomeSummaries {
    static constexpr int maxBytes = 4 * 1024 * 1024;
    QString path;
    QJsonObject entries;
    bool dirty = false;

    static QString keyFor(const MinecraftInstance* instance)
    {
        const QDir root(instance->componentRoot());
        // Patches can change the effective loader UID and trigger migrations.
        if (QFileInfo::exists(root.filePath("patches"))) return {};
        QFile pack(root.filePath("mmc-pack.json"));
        if (!pack.open(QIODevice::ReadOnly) || pack.size() > maxBytes) return {};
        const auto bytes = pack.readAll();
        if (bytes.isEmpty() || pack.error() != QFileDevice::NoError) return {};
        return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    }

   public:
    explicit HomeSummaries(bool enabled)
    {
        if (!enabled) return;
        path = QDir(APPLICATION->dataRoot()).filePath("cache/instance-summaries-v1.json");
        QFile file(path);
        if (file.open(QIODevice::ReadOnly) && file.size() <= maxBytes)
            entries = QJsonDocument::fromJson(file.readAll()).object();
    }

    void describe(MinecraftInstance* instance, QJsonObject& object)
    {
        const auto profile = instance->getPackProfile();
        const auto key = path.isEmpty() || profile->isLoaded() ? QString() : keyFor(instance);
        auto summary = entries.value(key).toArray();
        if (key.isEmpty() || summary.size() != 3 || !summary.at(0).isString() ||
            !summary.at(1).isString() || !summary.at(2).isString()) {
            // A summary miss must not pin an unloaded instance to this disk snapshot.
            std::unique_ptr<PackProfile> temporary;
            if (!key.isEmpty()) temporary = std::make_unique<PackProfile>(instance);
            auto* source = temporary ? temporary.get() : profile.get();
            const auto loader = nativeLoaderFor(source);
            summary = { loader.first, loader.second, source->getComponentVersion("net.minecraft") };
            // Do not cache failed loads or a file replaced during parsing.
            if (temporary && source->isLoaded() && keyFor(instance) == key) {
                if (entries.size() >= 8192) entries = {};
                entries.insert(key, summary);
                dirty = true;
            }
        }
        object.insert("loaderType", summary.at(0));
        object.insert("loaderVersion", summary.at(1));
        object.insert("minecraftVersion", summary.at(2));
    }

    void save() const
    {
        if (!dirty) return;
        const auto bytes = QJsonDocument(entries).toJson(QJsonDocument::Compact);
        if (bytes.size() > maxBytes || !QDir().mkpath(QFileInfo(path).absolutePath())) return;
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) file.commit();
    }
};

QJsonObject listInstances(bool home)
{
    QJsonArray instances;
    auto list = APPLICATION->instances();
    HomeSummaries summaries(home && list->count() >= LauncherApiStreams::progressiveHomeThreshold);
    for (int i = 0; i < list->count(); ++i) {
        const auto instance = list->at(i);
        const auto* vanilla = dynamic_cast<const VanillaInstance*>(instance);
        // Listing needs only metadata. PackProfile requests the private MMC
        // files through componentRoot() when a component is actually needed.
        QJsonObject object{ { "name", instance->name() },
                            { "type", instance->typeName() },
                            { "group", list->getInstanceGroup(instance->id()) },
                            { "icon", instance->iconKey() },
                            { "notes", instance->notes() },
                            { "running", instance->isRunning() },
                            { "managed", instance->isManagedPack() },
                            { "lastLaunch", instance->lastLaunch() },
                            { "playTimeSeconds", static_cast<qint64>(instance->totalTimePlayed()) },
                            { "format", QStringLiteral("prism") } };
        if (vanilla) {
            const auto& descriptor = vanilla->descriptor();
            object.insert("format", QStringLiteral("vanilla-compatible"));
            object.insert("dialect", descriptor.dialect);
            object.insert("provenance", descriptor.provenance.toJson());
            object.insert("lunaChanges", lunaChangesFor(descriptor));
            object.insert("loaderType", descriptor.loaderType);
            object.insert("loaderVersion", descriptor.loaderVersion);
            object.insert("minecraftVersion", descriptor.minecraftVersion);
            object.insert("vanillaCompatible", true);
            object.insert("gameDirectoryMode", vanilla->gameDirectoryMode());
            const auto gameRoot = vanilla->gameRoot();
            object.insert("gameRoot", gameRoot);
            object.insert("isolated", gameRoot != QDir::cleanPath(QDir(descriptor.layout.versionsRoot).absoluteFilePath("..")));
        } else {
            object.insert("vanillaCompatible", false);
            if (auto* minecraft = dynamic_cast<MinecraftInstance*>(instance)) {
                summaries.describe(minecraft, object);
            }
        }
        instances.append(InstanceObject::withIdentity(instance, std::move(object)));
    }
    summaries.save();
    return ApiResult::success(instances);
}

QJsonObject instanceInfo(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = InstanceObject::resolve(reference).get();
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference), 2);
    QJsonObject data{ { "name", instance->name() },
                      { "type", instance->typeName() },
                      { "group", APPLICATION->instances()->getInstanceGroup(instance->id()) },
                      { "root", instance->instanceRoot() },
                      { "gameRoot", instance->gameRoot() },
                      { "modsRoot", instance->modsRoot() },
                      { "icon", instance->iconKey() },
                      { "notes", instance->notes() },
                      { "running", instance->isRunning() },
                      { "managed", instance->isManagedPack() },
                      { "managedType", instance->getManagedPackType() },
                      { "managedId", instance->getManagedPackID() },
                      { "managedVersionId", instance->getManagedPackVersionID() },
                      { "lastLaunch", instance->lastLaunch() },
                      { "playTimeSeconds", static_cast<qint64>(instance->totalTimePlayed()) } };
    if (const auto minecraft = dynamic_cast<MinecraftInstance*>(instance)) {
        minecraft->getPackProfile()->ensureLoaded();
        data.insert("minecraftVersion", minecraft->getPackProfile()->getComponentVersion("net.minecraft"));
    }
    if (const auto vanilla = dynamic_cast<VanillaInstance*>(instance)) {
        const auto& descriptor = vanilla->descriptor();
        // Keep the legacy instance.info response in lockstep with
        // InstanceObject::snapshot()/instance.list.  Neo UI opens the
        // standalone editor through this operation, so omitting these
        // discriminator fields makes every external instance look like a
        // native Prism instance there.
        data.insert("format", QStringLiteral("vanilla-compatible"));
        data.insert("vanillaCompatible", true);
        data.insert("gameDirectoryMode", vanilla->settings()->get("VanillaGameDirectoryMode").toString());
        data.insert("isolated", vanilla->gameRoot() != QDir::cleanPath(QDir(descriptor.layout.versionsRoot).absoluteFilePath("..")));
        data.insert("minecraftVersion", descriptor.minecraftVersion);
        data.insert("profileVersionId", descriptor.profileVersionId);
        data.insert("loaderType", descriptor.loaderType);
        data.insert("loaderVersion", descriptor.loaderVersion);
        data.insert("dialect", descriptor.dialect);
        data.insert("provenance", descriptor.provenance.toJson());
        data.insert("lunaChanges", lunaChangesFor(descriptor));
    } else {
        data.insert("format", QStringLiteral("prism"));
        data.insert("vanillaCompatible", false);
        if (const auto minecraft = dynamic_cast<const MinecraftInstance*>(instance)) {
            const auto loader = nativeLoaderFor(minecraft->getPackProfile().get());
            data.insert("loaderType", loader.first);
            data.insert("loaderVersion", loader.second);
        }
    }
    // Inspect only top-level names. Opening the editor must not create resource
    // directories or start a full resource scan (including icon extraction).
    const QDir game(instance->gameRoot());
    const QDir mods(instance->modsRoot());
    QJsonArray resources;
    if (!mods.isEmpty(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot))
        resources.append("mods");
    for (const auto& kind : { "coremods", "nilmods", "resourcepacks", "texturepacks", "shaderpacks", "datapacks" }) {
        const QDir folder(game.filePath(kind));
        if (folder.exists() && (QLatin1String(kind) == "nilmods" || !folder.isEmpty(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)))
            resources.append(kind);
    }
    const auto providers = mods.entryList({ "iris*.jar", "oculus*.jar", "optifine*.jar", "angelica*.jar", "nil-loader*.jar", "nilloader*.jar" },
                                          QDir::Files, QDir::Unsorted);
    for (const auto& file : providers) {
        const auto kind = file.startsWith("nil", Qt::CaseInsensitive) ? "nilmods" : "shaderpacks";
        if (!resources.contains(kind))
            resources.append(kind);
    }
    data.insert("resourceKinds", resources);
    return ApiResult::success(InstanceObject::withIdentity(instance, std::move(data)));
}

QJsonObject renameInstance(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto name = parameters.value("name").toString().trimmed();
    if (name.isEmpty())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "A non-empty instance name is required."), 2);
    const auto instance = InstanceObject::resolve(reference).get();
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference), 2);
    instance->setName(name);
    instance->saveNow();
    return ApiResult::success(InstanceObject::withIdentity(instance, { { "name", instance->name() } }));
}

QJsonObject groupInstance(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = InstanceObject::resolve(reference).get();
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference), 2);
    auto group = parameters.value("group").toString().simplified();
    if (group == "-")
        group.clear();
    APPLICATION->instances()->setInstanceGroup(instance->id(), group);
    if (APPLICATION->instances()->getInstanceGroup(instance->id()) != group)
        return ApiResult::failure(QObject::tr("Could not save the instance group. Reload the store and try again."), 2);
    return ApiResult::success(InstanceObject::withIdentity(instance, { { "group", group } }));
}

QJsonObject copyInstance(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = InstanceObject::resolve(reference).get();
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference), 2);
    const auto name = parameters.value("name").toString().trimmed();
    if (name.isEmpty())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "A name for the copied instance is required."), 2);

    InstanceCopyPrefs prefs;
    if (parameters.contains("copySaves"))
        prefs.enableCopySaves(parameters.value("copySaves").toBool());
    if (parameters.contains("keepPlaytime"))
        prefs.enableKeepPlaytime(parameters.value("keepPlaytime").toBool());
    if (parameters.contains("copyMods"))
        prefs.enableCopyMods(parameters.value("copyMods").toBool());
    if (parameters.contains("copyResourcePacks"))
        prefs.enableCopyResourcePacks(parameters.value("copyResourcePacks").toBool());
    if (parameters.contains("copyShaderPacks"))
        prefs.enableCopyShaderPacks(parameters.value("copyShaderPacks").toBool());
    if (parameters.contains("copyScreenshots"))
        prefs.enableCopyScreenshots(parameters.value("copyScreenshots").toBool());

    auto copyTask = new InstanceCopyTask(instance, prefs);
    copyTask->setName(name);
    copyTask->setIcon(parameters.value("icon").toString(instance->iconKey()));
    copyTask->setGroup(parameters.value("group").toString(APPLICATION->instances()->getInstanceGroup(instance->id())));
    Task::Ptr task(APPLICATION->instances()->wrapInstanceTask(copyTask));
    QString error;
    if (!ApiSupport::wait(api, task.get(), interaction, error))
        return ApiResult::failure(error);
    if (auto* copied = APPLICATION->instances()->getInstanceById(copyTask->committedInstanceId()))
        return ApiResult::success(InstanceObject::withIdentity(copied, { { "name", copied->name() } }));
    return ApiResult::success(QJsonObject{ { "name", name } });
}

QJsonObject updateInstance(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = InstanceObject::resolve(reference).get();
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference), 2);
    if (instance->isRunning())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "A running instance cannot be updated."), 2);
    QString error;
    if (auto* minecraft = dynamic_cast<MinecraftInstance*>(instance)) {
        minecraft->loadSpecificSettings();
        MinecraftLoadAndCheck load(minecraft, Net::Mode::Online);
        if (!ApiSupport::wait(api, &load, interaction, error))
            return ApiResult::failure(error);
    }
    const auto updateTasks = instance->createUpdateTask();
    if (updateTasks.isEmpty())
        return ApiResult::success(InstanceObject::withIdentity(instance, { { "updated", false } }));
    auto task = makeShared<SequentialTask>(QCoreApplication::translate("OperationService", "Update instance %1").arg(instance->name()));
    for (const auto& updateTask : updateTasks)
        task->addTask(updateTask);
    if (!ApiSupport::wait(api, task.get(), interaction, error))
        return ApiResult::failure(error);
    int syncedProfiles = 0;
    const auto profileDir = QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("sync-profiles"));
    const auto profileFiles = QDir(profileDir).entryInfoList({ QStringLiteral("*.json") }, QDir::Files | QDir::Readable);
    for (const auto& profileFile : profileFiles) {
        QString profileError;
        auto profile = SyncEngine::loadProfile(APPLICATION->dataRoot(), QFileInfo(profileFile).baseName(), &profileError);
        if (!profileError.isEmpty() || !profile.autoAfterUpdate)
            continue;
        // Persisted sync endpoints are IDs or UUIDs, never display names.
        auto* list = APPLICATION->instances();
        auto* client = list->getInstanceByIdOrUuid(profile.clientInstanceId);
        if (!client || client->isRunning() || !list->isInstanceWritable(client->id()))
            continue;
        const auto serverIds = profile.serverInstanceIds.isEmpty() ? QStringList{ profile.serverInstanceId } : profile.serverInstanceIds;
        QList<BaseInstance*> servers;
        for (const auto& serverId : serverIds) {
            auto* server = list->getInstanceByIdOrUuid(serverId);
            if (server && server != client && !servers.contains(server))
                servers.append(server);
        }
        if (client != instance && !servers.contains(instance))
            continue;
        for (auto* server : servers) {
            if (server->isRunning() || !list->isInstanceWritable(server->id())) continue;
            const auto syncPlan = SyncEngine::plan(profile, client->gameRoot(), server->gameRoot());
            if (!syncPlan.valid || !syncPlan.conflicts.isEmpty()) continue;
            if (SyncEngine::apply(profile, syncPlan, client->gameRoot(), server->gameRoot(), &profileError))
                ++syncedProfiles;
        }
        SyncEngine::saveProfile(APPLICATION->dataRoot(), profile, &profileError);
    }
    return ApiResult::success(InstanceObject::withIdentity(instance, { { "updated", true }, { "autoSyncedProfiles", syncedProfiles } }));
}

QJsonObject deleteInstance(const QJsonObject& parameters)
{
    if (!parameters.value("confirm").toBool())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance deletion requires confirm=true."), 2);
    const auto reference = parameters.value("instance").toString();
    const auto instance = InstanceObject::resolve(reference).get();
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference), 2);
    if (instance->isRunning())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "A running instance cannot be deleted."), 2);
    const auto linked = APPLICATION->instances()->getLinkedInstancesById(instance->id());
    if (!linked.isEmpty() && !parameters.value("force").toBool())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "The instance is linked by: %1. Use force=true to continue.").arg(linked.join(", ")), 2);
    const auto id = instance->id();
    // Both deletion paths can invalidate the instance before returning.
    const bool permanent = parameters.value("permanent").toBool();
    const auto data = InstanceObject::withIdentity(instance, { { "name", instance->name() }, { "permanent", permanent } });
    if (permanent) {
        const auto root = instance->instanceRoot();
        APPLICATION->instances()->deleteInstance(id);
        if (QFileInfo::exists(root))
            return ApiResult::failure(QCoreApplication::translate("OperationService", "The instance could not be completely deleted."));
    } else if (!APPLICATION->instances()->trashInstance(id)) {
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Could not move the instance to the trash. Close programs using its files and check folder permissions and trash availability."));
    }
    // A subsequent request may immediately reuse this folder. Do not wait for
    // the debounced filesystem notification to retire its old UUID and ID.
    emit APPLICATION->instances()->instancesChanged();
    return ApiResult::success(data);
}

QJsonObject undoDeleteInstance()
{
    if (!APPLICATION->instances()->trashedSomething())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "There is no trashed instance to restore."), 2);
    if (!APPLICATION->instances()->undoTrashInstance())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "The trashed instance or its shortcuts could not be completely restored."));
    return ApiResult::success(QJsonObject{ { "restored", true } });
}
}  // namespace

QJsonObject LauncherApiModel::groupInstances(const QString& session, const QJsonArray& references, QString group)
{
    if (references.isEmpty()) return ApiResult::failure(QObject::tr("Select at least one instance."), 2);
    group = group.simplified();
    if (group == "-") group.clear();
    if (group == "__regular") return ApiResult::failure(QObject::tr("Reserved group name."), 2);

    auto& shared = InstanceCollaboration::instance();
    auto* list = APPLICATION->instances();
    QSet<QString> ids;
    QStringList tokens;
    bool success = false;
    auto release = qScopeGuard([&] {
        for (const auto& token : tokens) shared.end(token, success);
    });
    // Resolve aliases and acquire every group field before the first model change.
    for (const auto& value : references) {
        auto* instance = InstanceObject::resolve(value.toString()).get();
        if (!instance || value.toString().isEmpty())
            return ApiResult::failure(QObject::tr("Instance not found: %1").arg(value.toString()), 2);
        if (ids.contains(instance->id())) continue;
        QString token;
        auto denied = shared.begin(session, "instance.group", { { "instance", InstanceObject::referenceFor(instance) } }, token);
        if (!denied.isEmpty()) {
            denied.insert("error", instance->name() + ": " + denied.value("error").toString());
            return denied;
        }
        tokens.append(token);
        ids.insert(instance->id());
    }
    for (const auto& id : ids) {
        list->setInstanceGroup(id, group);
        if (list->getInstanceGroup(id) != group)
            return ApiResult::failure(QObject::tr("Could not save the group for %1.").arg(id));
    }
    success = true;
    return ApiResult::success(QJsonObject{ { "count", int(ids.size()) }, { "group", group } });
}

void registerLauncherApiInstanceManagement(LauncherApi& api)
{
    using ApiSupport::schema;
    using ApiSupport::string;
    const auto instance = string("Instance ID, UUID, strict uuid:<UUID> reference, managed name, or display name.");
    const auto byInstance = schema({ { "instance", instance } }, { "instance" });
    const auto empty = ApiSchema::objectSchema({});
    api.registerOperation({ "instance.list", "List installed instances. home enables cached display summaries.",
                            schema({ { "home", ApiSupport::boolean() } }) },
                          [](const QJsonObject& p, UserInteraction&) { return listInstances(p.value("home").toBool()); });
    api.registerOperation({ "instance.info", "Read an installed instance.", byInstance },
                          [](const QJsonObject& p, UserInteraction&) { return instanceInfo(p); });
    api.registerOperation({ "instance.rename", "Rename an installed instance.",
                            schema({ { "instance", instance }, { "name", string("New name.") } }, { "instance", "name" }) },
                          [](const QJsonObject& p, UserInteraction&) { return renameInstance(p); });
    api.registerOperation({ "instance.group", "Move an instance to a group.",
                            schema({ { "instance", instance }, { "group", string("Group, or empty to clear.") } }, { "instance", "group" }) },
                          [](const QJsonObject& p, UserInteraction&) { return groupInstance(p); });

    api.registerOperation({ "instance.group-many", "Move selected instances into one group.",
                            schema({ { "instances", ApiSupport::strings() }, { "group", string("Group, or empty to clear.") } },
                                   { "instances", "group" }) },
                          [&api](const QJsonObject& p, UserInteraction&) {
                              return LauncherApiModel::groupInstances(api.sessionId(), p.value("instances").toArray(), p.value("group").toString());
                          });

    QJsonObject copyProperties{ { "instance", instance }, { "name", string("Name for the copy.") },
                                { "group", string("Optional group.") }, { "icon", string("Optional icon key.") } };
    // No schema defaults: absent flags leave InstanceCopyPrefs unchanged.
    for (const auto key : { "copySaves", "keepPlaytime", "copyMods", "copyResourcePacks", "copyShaderPacks", "copyScreenshots" })
        copyProperties.insert(key, ApiSupport::boolean());
    api.registerOperation({ "instance.copy", "Copy an installed instance.", schema(copyProperties, { "instance", "name" }) },
                          [&api](const QJsonObject& p, UserInteraction& interaction) { return copyInstance(api, p, interaction); });
    api.registerOperation({ "instance.update", "Run an instance update.", byInstance },
                          [&api](const QJsonObject& p, UserInteraction& interaction) { return updateInstance(api, p, interaction); });

    const auto flag = [](const QString& description) {
        return QJsonObject{ { "type", "boolean" }, { "description", description }, { "default", false } };
    };
    api.registerOperation({ "instance.delete", "Trash or permanently delete an instance.",
                            schema({ { "instance", instance }, { "confirm", flag("Confirm deletion.") },
                                     { "permanent", flag("Delete permanently.") }, { "force", flag("Ignore linked instances.") } },
                                   { "instance", "confirm" }),
                            {}, true },
                          [](const QJsonObject& p, UserInteraction&) { return deleteInstance(p); });
    api.registerOperation({ "instance.undo-delete", "Restore the most recently trashed instance.", empty },
                          [](const QJsonObject&, UserInteraction&) { return undoDeleteInstance(); });
}
