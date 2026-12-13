// SPDX-License-Identifier: MPL-2.0

#include "api/LauncherApiCore.h"
#include "api/LauncherApi.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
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
    auto list = APPLICATION->instances();
    auto instance = list->getInstanceById(reference);
    if (!instance)
        instance = list->getInstanceByManagedName(reference);
    if (!instance) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->at(i)->name().compare(reference, Qt::CaseInsensitive) == 0) {
                instance = list->at(i);
                break;
            }
        }
    }
    return instance;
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
    QJsonArray resources;
    for (const auto* resource : model->allResources())
        resources.append(ApiSupport::resourceSnapshot(*resource, includeIcons));
    return ApiResult::success(resources);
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
    return ApiResult::success(QJsonObject{ { "instance", instance->id() }, { "kind", kind }, { "fileName", QFileInfo(localPath).fileName() } });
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
    api.registerOperation({ "java.list", "List available Java installations.", objectSchema({}) },
                          [&api](const QJsonObject&, UserInteraction& interaction) { return listJava(api, interaction); });
}
