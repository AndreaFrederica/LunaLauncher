#include "FlameCheckUpdate.h"
#include "Application.h"
#include "FlameAPI.h"
#include "FlameModIndex.h"
#include "FlamePackIndex.h"

#include <QHash>
#include <list>
#include <memory>
#include <utility>

#include "Json.h"

#include "QObjectPtr.h"
#include "ResourceDownloadTask.h"

#include "minecraft/mod/tasks/GetModDependenciesTask.h"

#include "modplatform/ModIndex.h"
#include "net/ApiRequest.h"
#include "net/NetJob.h"
#include "tasks/Task.h"

static FlameAPI api;

bool FlameCheckUpdate::abort()
{
    bool result = false;
    if (m_task && m_task->canAbort()) {
        result = m_task->abort();
    }
    Task::abort();
    return result;
}

void FlameCheckUpdate::executeTask()
{
    setStatus(tr("Preparing resources for CurseForge..."));

    auto netJob = makeShared<NetJob>("Get latest versions", APPLICATION->network());
    connect(netJob.get(), &Task::finished, this, &FlameCheckUpdate::collectBlockedMods);

    connect(netJob.get(), &Task::progress, this, &FlameCheckUpdate::setProgress);
    connect(netJob.get(), &Task::stepProgress, this, &FlameCheckUpdate::propagateStepProgress);
    connect(netJob.get(), &Task::details, this, &FlameCheckUpdate::setDetails);
    for (auto* resource : m_resources) {
        auto project = std::make_shared<ModPlatform::IndexedPack>();
        project->addonId = resource->metadata()->project_id.toString();
        ResourceAPI::VersionSearchArgs args{};
        args.pack = project;
        args.resourceType = ModPlatform::ResourceType::Mod;
        if (!m_gameVersions.empty()) {
            args.mcVersions = std::list<Version>(m_gameVersions.begin(), m_gameVersions.end());
        }
        auto versionsUrlOptional = api.getVersionsURL(args);
        if (!versionsUrlOptional.has_value())
            continue;

        auto [task, response] = Net::ApiRequest::makeByteArray(versionsUrlOptional.value());

        connect(task.get(), &Task::succeeded, this, [this, resource, response] { getLatestVersionCallback(resource, response); });
        netJob->addNetAction(task);
    }
    m_task = netJob;
    m_task->start();
}

void FlameCheckUpdate::getLatestVersionCallback(Resource* resource, QByteArray* response)
{
    QJsonParseError parse_error{};
    QJsonDocument doc = QJsonDocument::fromJson(*response, &parse_error);
    if (parse_error.error != QJsonParseError::NoError) {
        qWarning() << "Error while parsing JSON response from latest mod version at" << parse_error.offset
                   << "reason:" << parse_error.errorString();
        qWarning() << *response;
        return;
    }

    // Fake pack with the necessary info to pass to the download task :)
    auto pack = std::make_shared<ModPlatform::IndexedPack>();
    pack->name = resource->name();
    pack->slug = resource->metadata()->slug;
    pack->addonId = resource->metadata()->project_id;
    pack->provider = ModPlatform::ResourceProvider::FLAME;
    try {
        auto obj = Json::requireObject(doc);
        auto arr = Json::requireArray(obj, "data");

        FlameMod::loadIndexedPackVersions(*pack, arr);
        pack->versions.removeIf([&](const auto& version) { return version.addonId.toString() != pack->addonId.toString(); });
    } catch (Json::JsonException& e) {
        qCritical() << "Failed to parse response from a version request.";
        qCritical() << e.what();
        qDebug() << doc;
    }
    setStatus(tr("Parsing the API response from CurseForge for '%1'...").arg(resource->name()));

    // Resolve the installed file before applying channel filters: a beta can be
    // newer than every release. Metadata-only entries have no file to downgrade.
    const auto metadata = resource->metadata();
    const auto currentId = metadata->file_id.toString();
    const bool installed = resource->status() != ResourceStatus::NOT_INSTALLED;
    QDateTime currentDate;
    const ModPlatform::IndexedVersion* current = nullptr;
    if (installed) {
        for (const auto& version : std::as_const(pack->versions)) {
            if (version.fileId.toString() == currentId) {
                current = &version;
                currentDate = QDateTime::fromString(version.date, Qt::ISODate);
                break;
            }
        }
        if (!currentDate.isValid()) {
            emit checkFailed(resource, tr("Could not determine the installed CurseForge file's publication date. Update skipped."));
            return;
        }
    }

    const auto latest_ver =
        api.getLatestVersion(pack->versions, m_loadersList, metadata->loaders, !m_loadersList.isEmpty(), m_releaseTypes, currentDate);
    if (current && !latest_ver) {
        // Dependency checks must describe the installed file, not an older release.
        m_deps.append(std::make_shared<GetModDependenciesTask::PackDependency>(pack, *current));
        return;
    }

    if (!latest_ver.has_value() || !latest_ver->addonId.isValid()) {
        QString reason;
        if (dynamic_cast<Mod*>(resource) != nullptr)
            reason =
                tr("No valid version found for this resource. It's probably unavailable for the current game "
                   "version / mod loader.");
        else
            reason = tr("No valid version found for this resource. It's probably unavailable for the current game version.");

        emit checkFailed(resource, reason);
        return;
    }

    if (latest_ver->downloadUrl.isEmpty() && latest_ver->fileId.toString() != currentId) {
        m_blocked[resource] = latest_ver->fileId.toString();
        return;
    }

    if (!latest_ver->hash.isEmpty() && (metadata->hash != latest_ver->hash || !installed)) {
        auto old_version = metadata->version_number;
        if (old_version.isEmpty()) {
            if (!installed)
                old_version = tr("Not installed");
            else
                old_version = tr("Unknown");
        }

        auto download_task = makeShared<ResourceDownloadTask>(pack, latest_ver.value(), m_resourceModel, true, "update");
        m_updates.emplace_back(pack->name, metadata->hash, old_version, latest_ver->version, latest_ver->version_type,
                               api.getModFileChangelog(latest_ver->addonId.toInt(), latest_ver->fileId.toInt()),
                               ModPlatform::ResourceProvider::FLAME, download_task, resource->enabled());
    }
    m_deps.append(std::make_shared<GetModDependenciesTask::PackDependency>(pack, latest_ver.value()));
}

void FlameCheckUpdate::collectBlockedMods()
{
    QStringList addonIds;
    QHash<QString, Resource*> quickSearch;
    for (auto const& resource : m_blocked.keys()) {
        auto addonId = resource->metadata()->project_id.toString();
        addonIds.append(addonId);
        quickSearch[addonId] = resource;
    }

    Task::Ptr projTask;
    QByteArray* response;

    if (addonIds.isEmpty()) {
        emitSucceeded();
        return;
    } else if (addonIds.size() == 1) {
        std::tie(projTask, response) = api.getProject(*addonIds.begin());
    } else {
        std::tie(projTask, response) = api.getProjects(addonIds);
    }

    connect(projTask.get(), &Task::succeeded, this, [this, response, addonIds, quickSearch] {
        auto pending = quickSearch;
        const auto failPending = [this, &pending](const QString& reason) {
            for (auto resource : pending)
                emit checkFailed(resource, reason);
        };
        QJsonParseError parse_error{};
        auto doc = QJsonDocument::fromJson(*response, &parse_error);
        if (parse_error.error != QJsonParseError::NoError) {
            qWarning() << "Error while parsing JSON response from Flame projects task at" << parse_error.offset
                       << "reason:" << parse_error.errorString();
            failPending(parse_error.errorString());
            return;
        }

        try {
            QJsonArray entries;
            if (addonIds.size() == 1)
                entries = { Json::requireObject(Json::requireObject(doc), "data") };
            else
                entries = Json::requireArray(Json::requireObject(doc), "data");

            for (auto entry : entries) {
                auto entry_obj = Json::requireObject(entry);

                auto id = QString::number(Json::requireInteger(entry_obj, "id"));

                auto resource = pending.take(id);
                if (!resource)
                    continue;

                ModPlatform::IndexedPack pack;
                setStatus(tr("Parsing API response from CurseForge for '%1'...").arg(resource->name()));
                if (auto result = Flame::Parse::loadIndexedPack(pack, entry_obj); !result) {
                    emit checkFailed(resource, result.error());
                    continue;
                }
                auto recover_url = QString("%1/download/%2").arg(pack.websiteUrl, m_blocked[resource]);
                emit checkFailed(resource, tr("Resource has a new update available, but is not downloadable using CurseForge."), recover_url);
            }
        } catch (Json::JsonException& e) {
            failPending(e.cause());
            return;
        }
        failPending(tr("CurseForge did not return the requested project."));
    });

    connect(projTask.get(), &Task::finished, this, &FlameCheckUpdate::emitSucceeded);  // do not care much about error
    connect(projTask.get(), &Task::progress, this, &FlameCheckUpdate::setProgress);
    connect(projTask.get(), &Task::stepProgress, this, &FlameCheckUpdate::propagateStepProgress);
    connect(projTask.get(), &Task::details, this, &FlameCheckUpdate::setDetails);
    m_task.reset(projTask);
    m_task->start();
}
