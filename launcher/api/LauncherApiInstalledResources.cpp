// SPDX-License-Identifier: MPL-2.0

#include "api/LauncherApiCore.h"
#include "api/LauncherApi.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QMap>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <memory>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "InstanceList.h"
#include "api/ApiTypes.h"
#include "api/LauncherApiObjects.h"
#include "api/LauncherApiSupport.h"
#include "api/ResourceModelSupport.h"
#include "java/JavaInstall.h"
#include "java/JavaInstallList.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/mod/ModAutoCategorize.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/PluginFolderModel.h"
#include "minecraft/mod/Resource.h"
#include "minecraft/mod/ResourceFolderModel.h"
#include "net/NetJob.h"
#include "net/Request.h"
#include "server/ServerInstance.h"

namespace {
using ApiSchema::stringProperty;
using ApiSchema::boolProperty;
using ApiSchema::objectSchema;
// The legacy schema omits an empty required array and publishes boolean defaults.
BaseInstance* findInstance(const QString& reference)
{
    return LauncherApiModel::InstanceObject::resolve(reference).get();
}

std::shared_ptr<ResourceFolderModel> findResourceModel(BaseInstance* instance, QString kind, const QString& world = {})
{
    kind = kind.toLower().remove('-').remove('_');
    if (!world.isEmpty()) return ApiSupport::worldDataPacks(instance, kind, world);
    if (auto server = dynamic_cast<ServerInstance*>(instance)) {
        if (kind == "mods") return server->loaderModList();
        if (kind == "plugins") return server->pluginList();
        return nullptr;
    }
    static const QMap<QString, int> indexes{ { "mods", 0 },           { "coremods", 1 },           { "nilmods", 2 },
                                             { "resourcepacks", 3 },  { "texturepacks", 4 },       { "shaderpacks", 5 },
                                             { "yesstevemodels", 6 }, { "customplayermodels", 7 }, { "schematics", 8 },
                                             { "datapacks", 9 } };
    if (!indexes.contains(kind))
        return nullptr;
    const auto client = dynamic_cast<MinecraftInstance*>(instance);
    if (!client) return nullptr;
    const auto lists = client->resourceLists();
    const auto index = indexes.value(kind);
    return index < lists.size() ? lists.at(index) : nullptr;
}

bool matchesResource(const Resource& resource, const QString& reference)
{
    return resource.internal_id() == reference || resource.fileinfo().fileName().compare(reference, Qt::CaseInsensitive) == 0 ||
           resource.getOriginalFileName().compare(reference, Qt::CaseInsensitive) == 0 ||
           resource.name().compare(reference, Qt::CaseInsensitive) == 0;
}

// Prefer parsed model objects. The directory fallback covers files not yet seen by the watcher.
Resource* findResource(const std::shared_ptr<ResourceFolderModel>& model, const QString& reference, std::unique_ptr<Resource>& fallback)
{
    ApiSupport::ensureResourceModelReady(model);
    for (auto* resource : model->allResources()) {
        if (matchesResource(*resource, reference))
            return resource;
    }
    const auto entries = model->dir().entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) {
        if (entry.fileName() == ".index")
            continue;
        auto resource = std::make_unique<Resource>(entry);
        if (matchesResource(*resource, reference)) {
            fallback = std::move(resource);
            return fallback.get();
        }
    }
    return nullptr;
}

QJsonObject listResources(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    const auto kind = parameters.value("kind").toString();
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    if (!model)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown or unavailable resource kind: %1").arg(kind), 2);

    const bool includeIcons = parameters.value("includeIcons").toBool(true);
    ApiSupport::ensureResourceModelReady(model, includeIcons);
    auto* modModel = dynamic_cast<ModFolderModel*>(model.get());
    if (modModel)
        modModel->reloadCategories();
    const auto instancePath = model->instDirPath();
    QJsonArray resources;
    for (const auto* resource : model->allResources()) {
        auto snapshot = ApiSupport::resourceSnapshot(*resource, instancePath, includeIcons);
        if (modModel) {
            const auto category = modModel->categoryForResource(*resource);
            if (!category.isEmpty())
                snapshot.insert("category", category);
        }
        resources.append(snapshot);
    }
    return ApiResult::success(resources);
}

QJsonObject getCategories(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    const auto kind = parameters.value("kind").toString("mods");
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    auto* modModel = dynamic_cast<ModFolderModel*>(model.get());
    if (!modModel)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Categories are only supported for mod folders."), 2);
    modModel->reloadCategories();
    return ApiResult::success(modModel->categoriesJson());
}

QJsonObject setCategories(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    const auto kind = parameters.value("kind").toString("mods");
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    auto* modModel = dynamic_cast<ModFolderModel*>(model.get());
    if (!modModel)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Categories are only supported for mod folders."), 2);
    if (!parameters.value("resources").isArray())
        return ApiResult::failure("resources must be an array of filenames.", 2);
    QStringList fileNames;
    for (const auto& item : parameters.value("resources").toArray()) {
        const auto name = item.toString().trimmed();
        if (!name.isEmpty())
            fileNames.append(name);
    }
    if (fileNames.isEmpty())
        return ApiResult::failure("At least one resource filename is required.", 2);
    modModel->reloadCategories();
    if (!modModel->setCategoryFor(fileNames, parameters.value("category").toString().trimmed()))
        return ApiResult::failure("Failed to save mod categories.");
    return ApiResult::success(modModel->categoriesJson());
}

QJsonObject manageCategory(const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    const auto kind = parameters.value("kind").toString("mods");
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    auto* modModel = dynamic_cast<ModFolderModel*>(model.get());
    if (!modModel)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Categories are only supported for mod folders."), 2);
    const auto action = parameters.value("action").toString().trimmed();
    const auto category = parameters.value("category").toString().trimmed();
    modModel->reloadCategories();
    bool ok = false;
    if (action == "add")
        ok = !category.isEmpty() && modModel->addCategory(category);
    else if (action == "rename")
        ok = modModel->renameCategory(category, parameters.value("newName").toString().trimmed());
    else if (action == "remove")
        ok = modModel->removeCategory(category);
    else
        return ApiResult::failure("action must be add, rename, or remove.", 2);
    if (!ok)
        return ApiResult::failure("Failed to update category.");
    return ApiResult::success(modModel->categoriesJson());
}

QJsonObject autoCategorizeMods(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    const auto kind = parameters.value("kind").toString("mods");
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    auto* modModel = dynamic_cast<ModFolderModel*>(model.get());
    if (!modModel)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Categories are only supported for mod folders."), 2);

    QSet<QString> filterFiles;
    if (parameters.value("resources").isArray()) {
        for (const auto& entry : parameters.value("resources").toArray()) {
            const QString key = ModCategoryStore::normalizeKey(entry.toString());
            if (!key.isEmpty())
                filterFiles.insert(key);
        }
    }

    QList<ModAutoCategorize::Item> items;
    for (int i = 0; i < modModel->size(); ++i) {
        const auto& mod = modModel->at(i);
        const QString key = ModCategoryStore::normalizeKey(mod.fileinfo().fileName());
        if (!filterFiles.isEmpty() && !filterFiles.contains(key))
            continue;
        items.append(ModAutoCategorize::Item::fromMod(mod));
    }

    const bool overwrite = parameters.value("overwrite").toBool(false);
    const QString localeParam = parameters.value("locale").toString().trimmed();
    const bool preferChinese = !localeParam.isEmpty()
                                   ? localeParam.startsWith(QStringLiteral("zh"), Qt::CaseInsensitive)
                                   : QLocale().name().startsWith(QStringLiteral("zh"), Qt::CaseInsensitive);

    auto result = std::make_shared<ModAutoCategorize::Result>();
    auto task = makeShared<ModAutoCategorize::AutoCategorizeTask>(modModel->dir(), items, overwrite, preferChinese, result);
    QString error;
    if (!ApiSupport::wait(api, task.get(), interaction, error))
        return ApiResult::failure(error);

    modModel->reloadCategories();
    QJsonObject payload = modModel->categoriesJson();
    payload.insert("totalConsidered", result->totalConsidered);
    payload.insert("categorized", result->categorized);
    payload.insert("skippedExisting", result->skippedExisting);
    payload.insert("unresolved", result->unresolved);
    return ApiResult::success(payload);
}

QJsonObject installResource(LauncherApi& api, const QTemporaryDir& downloads, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    if (instance->isRunning())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resources cannot be installed while the instance is running."), 2);
    const auto kind = parameters.value("kind").toString();
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    if (!model)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown or unavailable resource kind: %1").arg(kind), 2);
    const auto source = parameters.value("source").toString();
    if (source.isEmpty())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "A local path or direct URL is required."), 2);

    QString localPath;
    const QUrl url(source, QUrl::TolerantMode);
    if (url.isLocalFile()) {
        localPath = url.toLocalFile();
    } else if (QFileInfo::exists(source)) {
        localPath = QFileInfo(source).absoluteFilePath();
    } else if (url.isValid() && (url.scheme() == "http" || url.scheme() == "https")) {
        auto fileName = QFileInfo(url.path()).fileName();
        if (fileName.isEmpty())
            return ApiResult::failure(QCoreApplication::translate("OperationService", "The resource URL does not contain a file name."), 2);
        if (!downloads.isValid())
            return ApiResult::failure(downloads.errorString());
        localPath = FS::getUniqueResourceName(QDir(downloads.path()).filePath(fileName));
        auto job = makeShared<NetJob>("CLI::DownloadResource", APPLICATION->network());
        job->addNetAction(Net::Request::makeFile(url, localPath));
        QString error;
        if (!ApiSupport::wait(api, job.get(), interaction, error))
            return ApiResult::failure(error);
    } else {
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resource source is neither a local file nor a direct URL: %1").arg(source), 2);
    }
    if (!model->installResource(localPath))
        return ApiResult::failure(QCoreApplication::translate("OperationService", "The resource could not be installed."));
    return ApiResult::success(QJsonObject{ { "instance", instance->id() }, { "instanceReference", LauncherApiModel::InstanceObject::referenceFor(instance) }, { "kind", kind }, { "fileName", QFileInfo(localPath).fileName() } });
}

QJsonObject setResourceEnabled(const QJsonObject& parameters, bool enabled)
{
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    if (instance->isRunning())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resources cannot be changed while the instance is running."), 2);
    const auto kind = parameters.value("kind").toString();
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    if (!model)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown or unavailable resource kind: %1").arg(kind), 2);
    const auto resourceReference = parameters.value("resource").toString();
    std::unique_ptr<Resource> fallback;
    auto* resource = findResource(model, resourceReference, fallback);
    if (!resource)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resource not found: %1").arg(resourceReference), 2);
    if (resource->enabled() == enabled)
        return ApiResult::success(QJsonObject{ { "fileName", resource->fileinfo().fileName() }, { "enabled", enabled }, { "changed", false } });
    if (!resource->enable(enabled ? EnableAction::ENABLE : EnableAction::DISABLE)) {
        const auto action = enabled ? QCoreApplication::translate("OperationService", "enabled")
                                    : QCoreApplication::translate("OperationService", "disabled");
        return ApiResult::failure(QCoreApplication::translate("OperationService", "The resource could not be %1.").arg(action));
    }
    return ApiResult::success(QJsonObject{ { "fileName", resource->fileinfo().fileName() }, { "enabled", enabled }, { "changed", true } });
}

QJsonObject removeResource(const QJsonObject& parameters)
{
    if (!parameters.value("confirm").toBool())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resource removal requires confirm=true."), 2);
    const auto reference = parameters.value("instance").toString();
    const auto instance = findInstance(reference);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft instance not found: %1").arg(reference), 2);
    if (instance->isRunning())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resources cannot be removed while the instance is running."), 2);
    const auto kind = parameters.value("kind").toString();
    const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
    if (!model)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown or unavailable resource kind: %1").arg(kind), 2);
    const auto resourceReference = parameters.value("resource").toString();
    std::unique_ptr<Resource> fallback;
    auto* resource = findResource(model, resourceReference, fallback);
    if (!resource)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Resource not found: %1").arg(resourceReference), 2);
    const auto fileName = resource->fileinfo().fileName();
    if (!resource->destroy(model->indexDir(), parameters.value("preserveMetadata").toBool(), true))
        return ApiResult::failure(QCoreApplication::translate("OperationService", "The resource could not be removed."));
    // Resource::destroy removes the file immediately, while the model keeps
    // its in-memory snapshot until the asynchronous directory refresh. Wait
    // for that refresh before returning so a following API list observes the
    // removal deterministically.
    model->update();
    if (model->isUpdating()) {
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(model.get(), &ResourceFolderModel::updateFinished, &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        timeout.start(10000);
        loop.exec();
    }
    return ApiResult::success(QJsonObject{ { "fileName", fileName }, { "removed", true } });
}

QJsonObject listJava(LauncherApi& api, UserInteraction& interaction)
{
    auto list = APPLICATION->javalist();
    if (!list->isLoaded()) {
        auto task = list->getLoadTask();
        QString error;
        if (task && !ApiSupport::wait(api, task.get(), interaction, error))
            return ApiResult::failure(error);
    }
    QJsonArray installations;
    for (int i = 0; i < list->count(); ++i) {
        const auto java = std::dynamic_pointer_cast<JavaInstall>(list->at(i));
        if (!java)
            continue;
        installations.append(LauncherApiModel::JavaObject(java).snapshot());
    }
    return ApiResult::success(installations);
}

}  // namespace

void registerLauncherApiInstalledResources(LauncherApi& api)
{
    const QJsonObject common{ { "instance", stringProperty("Instance ID, managed name, or display name.") },
                              { "kind", stringProperty("Resource kind.") },
                              { "world", stringProperty("Optional world folder for datapacks.") } };
    auto list = common;
    list.insert("includeIcons", boolProperty("Include base64 resource icons. Disabling this avoids reading icons from archives.", true));
    api.registerOperation({ "resource.list", "List installed resources.", objectSchema(list, { "instance", "kind" }) },
                          [](const QJsonObject& parameters, UserInteraction&) { return listResources(parameters); });

    auto install = common;
    install.insert("source", stringProperty("Path or URL."));
    // Keep the staging directory alive across calls, as in the original per-service download store.
    api.registerOperation({ "resource.install", "Install a resource from a path or direct URL.",
                            objectSchema(install, { "instance", "kind", "source" }) },
                          [&api, downloads = std::make_shared<QTemporaryDir>()](const QJsonObject& parameters, UserInteraction& interaction) {
                              return installResource(api, *downloads, parameters, interaction);
                          });

    auto resource = common;
    resource.insert("resource", stringProperty("Resource ID, name, or file name."));
    const auto toggle = objectSchema(resource, { "instance", "kind", "resource" });
    api.registerOperation({ "resource.enable", "Enable an installed resource.", toggle },
                          [](const QJsonObject& parameters, UserInteraction&) { return setResourceEnabled(parameters, true); });
    api.registerOperation({ "resource.disable", "Disable an installed resource.", toggle },
                          [](const QJsonObject& parameters, UserInteraction&) { return setResourceEnabled(parameters, false); });

    resource.insert("confirm", boolProperty("Confirm removal."));
    resource.insert("preserveMetadata", boolProperty("Keep indexed metadata."));
    api.registerOperation({ "resource.remove", "Remove an installed resource.",
                            objectSchema(resource, { "instance", "kind", "resource", "confirm" }), {}, true },
                          [](const QJsonObject& parameters, UserInteraction&) { return removeResource(parameters); });

    api.registerOperation({ "resource.categories.get", "Get logical mod categories and assignments for an instance.",
                            objectSchema(common, { "instance" }) },
                          [](const QJsonObject& parameters, UserInteraction&) { return getCategories(parameters); });

    auto setCat = common;
    setCat.insert("resources", QJsonObject{ { "type", "array" }, { "items", QJsonObject{ { "type", "string" } } },
                                            { "description", "List of mod filenames to categorize." } });
    setCat.insert("category", stringProperty("Category name, or empty string to unassign."));
    api.registerOperation({ "resource.categories.set", "Assign or clear a logical category for one or more mods.",
                            objectSchema(setCat, { "instance", "resources" }), {}, true },
                          [](const QJsonObject& parameters, UserInteraction&) { return setCategories(parameters); });

    auto manageCat = common;
    manageCat.insert("action", stringProperty("add, rename, or remove."));
    manageCat.insert("category", stringProperty("Target category name."));
    manageCat.insert("newName", stringProperty("New category name when action is rename."));
    api.registerOperation({ "resource.categories.manage", "Add, rename, or remove a mod category.",
                            objectSchema(manageCat, { "instance", "action", "category" }), {}, true },
                          [](const QJsonObject& parameters, UserInteraction&) { return manageCategory(parameters); });

    auto autoCat = common;
    autoCat.insert("resources", QJsonObject{ { "type", "array" }, { "items", QJsonObject{ { "type", "string" } } },
                                             { "description", "Optional list of mod filenames to auto-categorize; defaults to all mods." } });
    autoCat.insert("overwrite", boolProperty("Overwrite existing manual categories.", false));
    autoCat.insert("locale", stringProperty("Optional UI locale for category labels (e.g. zh-CN or en-US)."));
    api.registerOperation({ "resource.categories.auto", "Auto-categorize installed mods using Modrinth and CurseForge metadata.",
                            objectSchema(autoCat, { "instance" }), {}, true },
                          [&api](const QJsonObject& parameters, UserInteraction& interaction) {
                              return autoCategorizeMods(api, parameters, interaction);
                          });

    api.registerOperation({ "java.list", "List available Java installations.", objectSchema({}) },
                          [&api](const QJsonObject&, UserInteraction& interaction) { return listJava(api, interaction); });
}
