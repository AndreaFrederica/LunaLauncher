// SPDX-License-Identifier: MPL-2.0
#include "LauncherApiCatalog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QPointer>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>
#include <QUrl>

#include "Application.h"
#include "DesktopServices.h"
#include "api/InstanceCollaboration.h"
#include "api/LauncherApiObjects.h"
#include "InstanceList.h"
#include "LauncherResources.h"
#include "ResourceDownloadTask.h"
#include "minecraft/mod/MetadataHandler.h"
#include "api/LauncherApiSupport.h"
#include "api/ResourceModelSupport.h"
#include "api/ApiTypes.h"
#include "cli/HeadlessBlockedMods.h"
#include "meta/Index.h"
#include "meta/MetadataProvider.h"
#include "meta/Version.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "minecraft/LibraryDownloadPatches.h"
#include "minecraft/mod/MetadataHandler.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/PluginFolderModel.h"
#include "minecraft/mod/ResourcePackFolderModel.h"
#include "minecraft/mod/ShaderPackFolderModel.h"
#include "minecraft/mod/DataPackFolderModel.h"
#include "modplatform/ResourceAPI.h"
#include "modplatform/EnsureMetadataTask.h"
#include "modplatform/modrinth/ModrinthAPI.h"
#include "modplatform/flame/FlameAPI.h"
#include "modplatform/hangar/HangarAPI.h"
#include "server/ServerInstance.h"
#include "SysInfo.h"
#include "java/JavaMetadata.h"
#include "modplatform/jsapi/JSAPIManager.h"
#include "minecraft/VersionFile.h"
#include "mcmod/McModIndex.h"
#include "net/ApiRequest.h"
#include "net/NetJob.h"
#include "tasks/SequentialTask.h"
#include "Json.h"

namespace {
using namespace ApiSupport;
using Pack = ModPlatform::IndexedPack;
using PackVersion = ModPlatform::IndexedVersion;
using Kind = ModPlatform::ResourceType;

class LunaPostAPI final : public ModrinthAPI {
   public:
    LunaPostAPI() : ModrinthAPI(true) {}

    std::optional<QString> getSearchURL(const SearchArgs& args) const override
    {
        QString type;
        switch (args.type) {
            case Kind::Mod: type = "mod"; break;
            case Kind::ResourcePack: type = "resourcepack"; break;
            case Kind::ShaderPack: type = "shader"; break;
            case Kind::Modpack: type = "modpack"; break;
            default: return std::nullopt;
        }
        // LunaPost accepts a top-level project_type parameter on its v2 endpoint.
        auto url = QString("%1/v2/search?project_type=%2&limit=25&offset=%3").arg(ModPlatform::LunaPostOrigin, type).arg(args.offset);
        if (args.search.has_value())
            url += "&query=" + args.search.value();
        return url;
    }

    QList<SortingMethod> getSortingMethods() const override { return {}; }
};

std::shared_ptr<ResourceAPI> provider(const QString& name)
{
    if (name == "modrinth") return std::make_shared<ModrinthAPI>();
    if (name == "lunapost") return std::make_shared<LunaPostAPI>();
    if (name == "curseforge") return std::make_shared<FlameAPI>();
    if (name == "hangar") return std::make_shared<HangarAPI>();
    if (name.startsWith("js:")) {
        const auto id = name.mid(3);
        if (!JSAPIManager::instance().isApiEnabled(id)) return {};
        return JSAPIManager::instance().getAPIById(id);
    }
    return {};
}

const QMap<QString, Kind> kinds{ { "mods", Kind::Mod }, { "plugins", Kind::Plugin }, { "resourcepacks", Kind::ResourcePack },
                               { "shaderpacks", Kind::ShaderPack }, { "datapacks", Kind::DataPack }, { "modpacks", Kind::Modpack },
                               { "worlds", Kind::World } };
QStringList supportedKinds(const QString& name)
{
    if (name.startsWith("js:")) {
        const auto api = JSAPIManager::instance().getAPIById(name.mid(3));
        QStringList result;
        if (!api || !JSAPIManager::instance().isApiEnabled(api->getMetadata().id)) return result;
        for (auto it = kinds.begin(); it != kinds.end(); ++it)
            if (api->getMetadata().supportedTypes.contains(static_cast<int>(it.value()))) result.append(it.key());
        return result;
    }
    if (name == "hangar") return { "plugins" };
    if (name == "lunapost") return { "mods", "resourcepacks", "shaderpacks", "modpacks" };
    if (name == "curseforge") return { "mods", "resourcepacks", "shaderpacks", "datapacks", "modpacks", "worlds" };
    return { "mods", "resourcepacks", "shaderpacks", "datapacks", "modpacks" };
}

QJsonObject packJson(const Pack& pack, bool includeMcMod = false, const QString& source = {})
{
    QJsonArray authors;
    for (const auto& author : pack.authors)
        authors.append(QJsonObject{ { "name", author.name }, { "url", author.url } });
    QJsonObject result{ { "projectId", pack.addonId.toString() }, { "name", pack.name }, { "slug", pack.slug },
             { "description", pack.description }, { "iconUrl", pack.logoUrl }, { "websiteUrl", pack.websiteUrl },
             { "authors", authors }, { "side", ModPlatform::SideUtils::toString(pack.side) },
             { "body", pack.extraData.body }, { "sourceUrl", pack.extraData.sourceUrl },
             { "issuesUrl", pack.extraData.issuesUrl }, { "wikiUrl", pack.extraData.wikiUrl }, { "discordUrl", pack.extraData.discordUrl } };
    if (pack.provider == ModPlatform::ResourceProvider::LUNAPOST || pack.provider == ModPlatform::ResourceProvider::MODRINTH || pack.provider == ModPlatform::ResourceProvider::FLAME ||
        pack.provider == ModPlatform::ResourceProvider::HANGAR)
        result.insert("providerUrl", ModPlatform::getMetaURL(pack.provider, pack.addonId));
    const auto providerName = pack.provider == ModPlatform::ResourceProvider::LUNAPOST ? QStringLiteral("lunapost")
                            : pack.provider == ModPlatform::ResourceProvider::MODRINTH ? QStringLiteral("modrinth")
                            : pack.provider == ModPlatform::ResourceProvider::FLAME ? QStringLiteral("curseforge")
                                                                                    : pack.provider == ModPlatform::ResourceProvider::HANGAR ? QStringLiteral("hangar") : QString{};
    if (!providerName.isEmpty()) {
        result.insert("providerMeta", QJsonObject{
            { providerName, QJsonObject{
                { "providerUrl", result.value("providerUrl") },
                { "projectUrl", pack.websiteUrl },
                { "sourceUrl", pack.extraData.sourceUrl },
            } },
        });
    }
    if (!source.isEmpty()) result.insert("provider", source);

    if (includeMcMod && pack.provider != ModPlatform::ResourceProvider::LUNAPOST) {
        auto match = McMod::Index::instance().findByProviderId(providerName, pack.addonId.toString());
        if (!match && providerName == QStringLiteral("curseforge"))
            match = McMod::Index::instance().findByProviderId(providerName, pack.slug);
        if (!match)
            match = McMod::Index::instance().find(QString{}, pack.name);

        if (match) {
            const auto& project = match->project;
            result.insert("mcmod", QJsonObject{
                { "id", project.id },
                { "url", McMod::Index::pageUrl(project.id) },
                { "searchUrl", McMod::Index::searchUrl(project.mainName) },
                { "name", project.mainName },
                { "secondaryName", project.secondaryName },
                { "abbreviation", project.abbreviation },
                { "matchedBy", match->matchedBy },
                { "curseForgeId", project.curseForgeId },
                { "modrinthId", project.modrinthId },
            });
        } else if (!pack.name.trimmed().isEmpty()) {
            result.insert("mcmod", QJsonObject{
                { "searchUrl", McMod::Index::searchUrl(pack.name) },
                { "matchedBy", "search" },
            });
        }
    }
    return result;
}
QJsonObject versionJson(const PackVersion& version)
{
    QJsonArray dependencies;
    for (const auto& dependency : version.dependencies)
        dependencies.append(QJsonObject{ { "projectId", dependency.addonId.toString() },
                                         { "type", ModPlatform::DependencyTypeUtils::toString(dependency.type) },
                                         { "versionId", dependency.version } });
    return { { "projectId", version.addonId.toString() }, { "versionId", version.fileId.toString() },
             { "name", version.version }, { "version", version.version_number }, { "type", version.version_type.toString() },
             { "minecraftVersions", QJsonArray::fromStringList(version.mcVersion) }, { "date", version.date },
             { "fileName", version.fileName }, { "downloadUrl", version.downloadUrl }, { "requiresManualDownload", version.downloadUrl.isEmpty() }, { "hashType", version.hash_type },
             { "hash", version.hash }, { "loaders", flagNames(version.loaders, modLoaders()) },
             { "pluginLoaders", flagNames(version.pluginLoaders, pluginLoaders()) },
             { "changelog", version.changelog }, { "dependencies", dependencies } };
}

bool downloadResource(LauncherApi& api, const Pack::Ptr& pack, PackVersion version, ResourceFolderModel* model, UserInteraction& ui, QString& error, bool indexed = true, std::shared_ptr<ResourceFolderModel> owner = {}, bool replace = false)
{
    if (version.downloadUrl.isEmpty()) {
        if (pack->provider != ModPlatform::ResourceProvider::FLAME) { error = "Provider did not supply a downloadable file."; return false; }
        const auto page = (pack->websiteUrl.isEmpty() ? ModPlatform::getMetaURL(pack->provider, pack->addonId) : pack->websiteUrl) + "/download/" + version.fileId.toString();
        QList<BlockedMod> blocked{ { version.fileName, page, version.hash, false, {} } };
        if (!resolveHeadlessBlockedMods(blocked, version.hash_type, error)) return false;
        version.downloadUrl = QUrl::fromLocalFile(blocked.first().localPath).toString();
    }
    if (api.deferInstall && owner) {
        const auto dir = model->dir();
        if (!indexed) {
            api.installSteps.append({ [owner, pack, version]() -> Task::Ptr {
                return makeShared<ResourceDownloadTask>(pack, version, owner.get(), false);
            }, {} });
            return true;
        }
        const auto index = model->indexDir();
        QStringList keys{ dir.absoluteFilePath(version.fileName).toCaseFolded(),
                          index.absoluteFilePath(pack->addonId.toString()).toCaseFolded(),
                          index.absoluteFilePath(pack->slug.isEmpty() ? pack->addonId.toString() : pack->slug).toCaseFolded() };
        const auto old = Metadata::get(index, pack->addonId);
        if (old.isValid()) keys << dir.absoluteFilePath(old.filename).toCaseFolded();
        api.installSteps.append({ [owner, pack, version, replace]() -> Task::Ptr {
            if (!replace && QFileInfo::exists(owner->dir().absoluteFilePath(version.fileName))) return Task::Ptr();
            return makeShared<ResourceDownloadTask>(pack, version, owner.get(), true);
        }, keys });
        return true;
    }
    return wait(api, makeShared<ResourceDownloadTask>(pack, version, model, indexed), ui, error);
}

template <typename T>
struct Reply {
    T data{};
    QString error;
    bool delivered = false;
    ResourceAPI::Callback<T> callbacks()
    {
        return { [this](T& value) { data = value; delivered = true; },
                 [this](const QString& message, int) { error = message; },
                 [this] { error = QStringLiteral("The task was cancelled."); } };
    }
    bool finish(LauncherApi& api, const Task::Ptr& task, UserInteraction& interaction)
    {
        if (!wait(api, task, interaction, error)) return false;
        if (!delivered && error.isEmpty()) error = QStringLiteral("Provider returned an invalid response.");
        return delivered && error.isEmpty();
    }
};

// LunaPost exposes compatibility only on individual hits. Fetch successive
// pages as needed while allowing other providers' searches to run alongside it.
class LunaPostSearch final : public SequentialTask {
   public:
    LunaPostSearch(ResourceAPI& service, ResourceAPI::SearchArgs args, Reply<QList<Pack::Ptr>>& reply)
        : SequentialTask(QObject::tr("Search LunaPost")), service(service), args(std::move(args)), reply(reply),
          matchingOffset(this->args.offset), loaders(this->args.loaders ? ModrinthAPI::getModLoaderStrings(*this->args.loaders) : QStringList{})
    {
        this->args.offset = 0;
        enqueuePage();
    }

   private:
    void enqueuePage()
    {
        auto [action, response] = Net::ApiRequest::makeByteArray(QUrl(service.getSearchURL(args).value()));
        auto job = makeShared<NetJob>(objectName(), APPLICATION->network());
        job->setAskRetry(false);
        job->addNetAction(action);
        connect(job.get(), &Task::succeeded, this, [this, bytes = response] { readPage(*bytes); });
        addTask(job);
    }

    void readPage(const QByteArray& bytes)
    {
        const auto hits = QJsonDocument::fromJson(bytes).object().value("hits");
        if (!hits.isArray()) {
            reply.error = QObject::tr("LunaPost returned an invalid search response.");
            return;
        }
        for (const auto& hit : hits.toArray()) {
            auto project = hit.toObject();
            const auto versions = project.value("game_versions").toArray();
            if (args.versions && std::none_of(args.versions->begin(), args.versions->end(), [&](const auto& version) {
                    return versions.contains(version.toString());
                })) continue;
            const auto projectLoaders = project.value("loaders").toArray();
            if (!loaders.isEmpty() && std::none_of(loaders.begin(), loaders.end(), [&](const auto& loader) {
                    return projectLoaders.contains(loader);
                })) continue;
            if (matched++ < matchingOffset)
                continue;
            auto pack = std::make_shared<Pack>();
            try {
                service.loadIndexedPack(*pack, project);
                reply.data.append(pack);
            } catch (const JSONValidationError&) {
                continue;
            }
            if (reply.data.size() == pageSize) break;
        }
        if (reply.data.size() < pageSize && hits.toArray().size() == pageSize) {
            args.offset += pageSize;
            enqueuePage();
        } else {
            reply.delivered = true;
        }
    }

    ResourceAPI& service;
    ResourceAPI::SearchArgs args;
    Reply<QList<Pack::Ptr>>& reply;
    const int matchingOffset;
    const QStringList loaders;
    int matched = 0;
    static constexpr int pageSize = 25;
};

Task::Ptr projectSearchTask(ResourceAPI& service, ResourceAPI::SearchArgs args, Reply<QList<Pack::Ptr>>& reply)
{
    if (dynamic_cast<LunaPostAPI*>(&service) && (args.versions || args.loaders))
        return Task::Ptr(new LunaPostSearch(service, std::move(args), reply));
    return service.searchProjects(std::move(args), reply.callbacks());
}

struct Filters {
    std::optional<std::list<::Version>> versions;
    std::optional<ModPlatform::ModLoaderTypes> loaders;
    std::optional<ModPlatform::PluginLoaderTypes> plugins;
    bool parse(const QJsonObject& p)
    {
        if (p.contains("minecraftVersion")) {
            const auto version = p.value("minecraftVersion").toString();
            if (!identifier(version)) return false;
            versions = std::list<::Version>{ ::Version(version) };
        }
        if (p.contains("loaders")) {
            ModPlatform::ModLoaderTypes flags;
            if (!parseFlags(p.value("loaders"), modLoaders(), flags)) return false;
            // Cleanroom is a Forge-compatible 1.12 fork. Resource providers
            // expose Forge filters and their returned versions carry the
            // Forge bit, so normalize the provider-facing filter here while
            // keeping Cleanroom as a distinct loader everywhere else.
            if (flags.testFlag(ModPlatform::Cleanroom)) {
                flags.setFlag(ModPlatform::Cleanroom, false);
                flags.setFlag(ModPlatform::Forge, true);
            }
            if (flags) loaders = flags;
        }
        if (p.contains("pluginLoaders")) {
            ModPlatform::PluginLoaderTypes flags;
            if (!parseFlags(p.value("pluginLoaders"), pluginLoaders(), flags)) return false;
            if (flags) plugins = flags;
        }
        return true;
    }
};

bool projectIdValid(const QString& id, const QString& source)
{
    if (source == "hangar") {
        const auto parts = id.split('/');
        return parts.size() <= 2 && std::all_of(parts.begin(), parts.end(), identifier);
    }
    if (source == "curseforge") {
        bool ok;
        const auto number = id.toLongLong(&ok);
        return ok && number > 0;
    }
    return identifier(id);
}

std::shared_ptr<ResourceFolderModel> resourceModel(BaseInstance* instance, const QString& kind, const QString& world = {})
{
    if (!world.isEmpty()) return worldDataPacks(instance, kind, world);
    if (const auto client = dynamic_cast<MinecraftInstance*>(instance)) {
        if (kind == "mods") return client->loaderModList();
        if (kind == "resourcepacks") return client->resourcePackList();
        if (kind == "shaderpacks") return client->shaderPackList();
        if (kind == "datapacks") return client->dataPackList();
    } else if (const auto server = dynamic_cast<ServerInstance*>(instance)) {
        if (kind == "mods") return server->loaderModList();
        if (kind == "plugins") return server->pluginList();
    }
    return {};
}

bool safeFilename(const QString& name)
{
    static const QRegularExpression forbidden(R"([<>:"/\\|?*\x00-\x1f])");
    static const QRegularExpression reserved(R"(^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])($|\.))", QRegularExpression::CaseInsensitiveOption);
    return !name.isEmpty() && name != "." && name != ".." && !name.endsWith('.') && !name.endsWith(' ') &&
           !forbidden.match(name).hasMatch() && !reserved.match(name).hasMatch();
}

QString mcmodProjectId(const McMod::Project& project, const QString& source)
{
    if (source == QStringLiteral("modrinth")) return project.modrinthId;
    if (source == QStringLiteral("curseforge")) return project.curseForgeId;
    return {};
}

QJsonObject searchAggregate(LauncherApi& api, const QJsonObject& p, UserInteraction& interaction)
{
    const auto kind = p.value("kind").toString();
    if (kind != QStringLiteral("mods"))
        return ApiResult::failure("resource.search.v2 currently supports mods only.", 2);

    QStringList sources;
    const auto providerValues = p.value("providers");
    if (providerValues.isArray()) {
        for (const auto& value : providerValues.toArray()) {
            const auto source = value.toString().trimmed();
            if (!source.isEmpty() && !sources.contains(source)) sources.append(source);
        }
    }
    if (sources.isEmpty() && !p.value("provider").toString().isEmpty()) sources.append(p.value("provider").toString());
    if (sources.isEmpty()) sources = { QStringLiteral("modrinth"), QStringLiteral("curseforge") };

    Filters filters;
    if (!filters.parse(p)) return ApiResult::failure("Invalid Minecraft version or loader filter.", 2);
    const auto offset = p.value("offset").toInt(0);
    if (offset < 0 || offset > 100000) return ApiResult::failure("offset must be between 0 and 100000.", 2);

    const auto originalQuery = p.value("query").toString().trimmed();
    const bool mcmodEnabled = APPLICATION->settings()->get("McModSearchEnabled").toBool();
    const auto translatedQuery = mcmodEnabled ? McMod::Index::instance().translateSearchTerm(originalQuery) : originalQuery;
    const auto mcmodMatch = mcmodEnabled ? McMod::Index::instance().findByName(originalQuery) : std::nullopt;
    QJsonArray projects;
    QSet<QString> seen;
    QHash<QString, int> positions;
    QStringList errors;
    bool providerSucceeded = false;
    bool mayHaveMore = false;

    auto append = [&](const Pack::Ptr& pack, const QString& source) {
        if (!pack) return;
        const auto object = packJson(*pack, true, source);
        const auto mcmod = object.value("mcmod").toObject();
        const auto projectId = object.value("projectId").toString();
        const auto mcmodId = mcmod.value("id").toInteger();
        // Name-only matches need not be the same project (e.g. unofficial forks).
        const auto platform = object.value("providerMeta").toObject().keys().value(0, source);
        const auto key = mcmodId && mcmod.value("matchedBy").toString().endsWith("-id")
                       ? QStringLiteral("mcmod:%1").arg(mcmodId)
                       : platform + QLatin1Char(':') + projectId;
        if (!projectId.isEmpty() && !seen.contains(key)) {
            seen.insert(key);
            positions.insert(key, projects.size());
            projects.append(object);
        } else if (!projectId.isEmpty() && positions.contains(key)) {
            // Keep one visible result per MCMod entry, but retain each
            // provider's own project/source metadata for the links shown by
            // the UI. MCMod data remains a fallback and never overwrites
            // provider-owned metadata.
            const auto index = positions.value(key);
            auto merged = projects.at(index).toObject();
            auto providerMeta = merged.value("providerMeta").toObject();
            const auto incomingMeta = object.value("providerMeta").toObject();
            for (auto it = incomingMeta.constBegin(); it != incomingMeta.constEnd(); ++it)
                providerMeta.insert(it.key(), it.value());
            merged.insert("providerMeta", providerMeta);
            projects.replace(index, merged);
        }
    };

    struct ProviderSearch {
        QString source;
        std::shared_ptr<ResourceAPI> service;
        Reply<Pack::Ptr> exact;
        Reply<QList<Pack::Ptr>> search;
        Task::Ptr exactTask, searchTask;
    };
    std::list<ProviderSearch> searches; // Provider callbacks reference stable reply objects.
    auto batch = makeShared<ConcurrentTask>(QObject::tr("Search mod providers"));
    for (const auto& source : sources) {
        auto service = provider(source);
        if (!service || !supportedKinds(source).contains(kind)) {
            errors.append(source + QStringLiteral(": unsupported provider"));
            continue;
        }

        auto& pending = searches.emplace_back();
        pending.source = source;
        pending.service = service;

        // A MCMod binding is authoritative for an exact title. Fetching by
        // provider key avoids relying on provider-specific full-text ranking.
        if (offset == 0 && mcmodMatch) {
            const auto projectId = mcmodProjectId(mcmodMatch->project, source);
            if (!projectId.isEmpty() && projectIdValid(projectId, source)) {
                auto pack = std::make_shared<Pack>();
                pack->addonId = source == QStringLiteral("curseforge") ? QVariant(projectId.toLongLong()) : QVariant(projectId);
                pack->provider = source == QStringLiteral("modrinth") ? ModPlatform::ResourceProvider::MODRINTH : ModPlatform::ResourceProvider::FLAME;
                pending.exactTask = service->getProjectInfo({ pack }, pending.exact.callbacks());
                if (pending.exactTask) batch->addTask(pending.exactTask);
            }
        }

        ResourceAPI::SearchArgs args;
        args.type = Kind::Mod;
        args.offset = offset;
        const auto query = source == "lunapost" ? originalQuery : translatedQuery;
        if (!query.isEmpty()) args.search = QString::fromLatin1(QUrl::toPercentEncoding(query));
        args.versions = filters.versions;
        args.loaders = filters.loaders;
        args.pluginLoaders = filters.plugins;
        args.openSource = p.value("openSource").toBool();
        const auto sort = p.value("sort").toString();
        if (!sort.isEmpty()) {
            for (const auto& method : service->getSortingMethods())
                if (method.name == sort) { args.sorting = method; break; }
        }
        pending.searchTask = projectSearchTask(*service, std::move(args), pending.search);
        if (pending.searchTask) batch->addTask(pending.searchTask);
    }

    QString batchError;
    wait(api, batch, interaction, batchError);
    if (api.isCancellationRequested() || batch->getState() == Task::State::AbortedByUser)
        return ApiResult::failure(QObject::tr("Search cancelled."));
    for (auto& pending : searches) {
        const auto& source = pending.source;
        if (pending.exact.delivered && pending.exact.data) {
            append(pending.exact.data, source);
            providerSucceeded = true;
        } else if (!pending.exact.error.isEmpty()) {
            errors.append(source + QStringLiteral(": ") + pending.exact.error);
        }
        const auto& reply = pending.search;
        if (!pending.searchTask || !pending.searchTask->wasSuccessful() || !reply.delivered || !reply.error.isEmpty()) {
            QString error = reply.error;
            if (error.isEmpty() && pending.searchTask) error = pending.searchTask->failReason();
            if (error.isEmpty()) error = QObject::tr("Provider returned an invalid response.");
            errors.append(source + QStringLiteral(": ") + error);
            continue;
        }
        providerSucceeded = true;
        mayHaveMore = mayHaveMore || reply.data.size() >= 25;
        for (const auto& pack : reply.data) append(pack, source);
    }

    if (!providerSucceeded && projects.isEmpty())
        return ApiResult::failure(errors.isEmpty() ? QStringLiteral("All resource providers failed.") : errors.join(QStringLiteral("; ")));

    QJsonObject result{ { "results", projects }, { "providers", QJsonArray::fromStringList(sources) },
                        { "query", originalQuery }, { "translatedQuery", translatedQuery },
                        { "offset", offset }, { "pageSize", 25 },
                        { "nextOffset", offset + 25 }, { "mayHaveMore", mayHaveMore } };
    if (mcmodMatch) {
        const auto& project = mcmodMatch->project;
        result.insert("mcmod", QJsonObject{ { "id", project.id }, { "name", project.mainName },
                                             { "matchedBy", mcmodMatch->matchedBy },
                                             { "url", McMod::Index::pageUrl(project.id) } });
    }
    if (!errors.isEmpty()) result.insert("warnings", QJsonArray::fromStringList(errors));
    return ApiResult::success(result);
}

QJsonObject browse(LauncherApi& api, const QString& operation, const QJsonObject& p, UserInteraction& interaction)
{
    const auto source = p.value("provider").toString();
    auto service = provider(source);
    if (!service) return ApiResult::failure("Unknown provider; see resource.providers.", 2);
    const auto kind = p.value("kind").toString();
    if (!supportedKinds(source).contains(kind)) return ApiResult::failure("This provider does not support the requested kind.", 2);
    Filters filters;
    if (!filters.parse(p)) return ApiResult::failure("Invalid Minecraft version or loader filter.", 2);
    if (kind == "worlds") filters.loaders.reset();

    if (operation == "resource.search") {
        ResourceAPI::SearchArgs args;
        args.type = kinds.value(kind);
        args.offset = p.value("offset").toInt(0);
        if (args.offset < 0 || args.offset > 100000) return ApiResult::failure("offset must be between 0 and 100000.", 2);
        if (p.contains("query")) {
            auto query = p.value("query").toString();
            if (kind == "mods" && APPLICATION->settings()->get("McModSearchEnabled").toBool())
                query = McMod::Index::instance().translateSearchTerm(query);
            args.search = QString::fromLatin1(QUrl::toPercentEncoding(query));
        }
        args.versions = filters.versions;
        args.loaders = filters.loaders;
        args.pluginLoaders = filters.plugins;
        args.openSource = p.value("openSource").toBool();
        const auto sort = p.value("sort").toString();
        if (!sort.isEmpty()) {
            for (const auto& method : service->getSortingMethods())
                if (method.name == sort) args.sorting = method;
            if (!args.sorting) return ApiResult::failure("Unknown sorting method. See resource.providers.", 2);
        }
        Reply<QList<Pack::Ptr>> reply;
        if (!reply.finish(api, projectSearchTask(*service, std::move(args), reply), interaction)) return ApiResult::failure(reply.error);
        QJsonArray projects;
        for (const auto& pack : reply.data) projects.append(packJson(*pack, kind == "mods", source));
        return ApiResult::success(QJsonObject{ { "provider", source }, { "projects", projects },
            { "offset", p.value("offset").toInt() }, { "pageSize", 25 }, { "nextOffset", p.value("offset").toInt() + projects.size() },
            { "mayHaveMore", projects.size() == 25 } });
    }

    const auto projectId = p.value("projectId").toString();
    if (!projectIdValid(projectId, source)) return ApiResult::failure("Invalid projectId.", 2);
    auto pack = std::make_shared<Pack>();
    pack->addonId = source == "curseforge" ? QVariant(projectId.toLongLong()) : QVariant(projectId);
    pack->provider = source == "lunapost" ? ModPlatform::ResourceProvider::LUNAPOST :
                     source == "modrinth" ? ModPlatform::ResourceProvider::MODRINTH :
                     source == "curseforge" ? ModPlatform::ResourceProvider::FLAME : ModPlatform::ResourceProvider::HANGAR;
    if (operation == "resource.project" || operation == "resource.install-version") {
        Reply<Pack::Ptr> reply;
        const auto task = service->getProjectInfo({ pack }, reply.callbacks());
        if (!reply.finish(api, task, interaction)) return ApiResult::failure(reply.error);
        if (pack->name.isEmpty()) return ApiResult::failure("Provider returned an invalid project.");
        if (operation == "resource.project") return ApiResult::success(packJson(*pack, kind == "mods", source));
    }
    if (operation == "resource.resolve-dependency") {
        if (source == "lunapost") return ApiResult::failure("LunaPost dependency resolution is unavailable.", 2);
        if (source == "hangar") return ApiResult::failure("Hangar does not support dependency resolution.", 2);
        if (!filters.versions) return ApiResult::failure("minecraftVersion is required for dependency resolution.", 2);
        ResourceAPI::DependencySearchArgs args;
        args.dependency = { pack->addonId, ModPlatform::DependencyType::Required, p.value("versionId").toString() };
        if (!args.dependency.version.isEmpty() && !identifier(args.dependency.version)) return ApiResult::failure("Invalid versionId.", 2);
        args.mcVersion = filters.versions->front();
        args.loader = filters.loaders.value_or(ModPlatform::ModLoaderTypes{});
        Reply<PackVersion> reply;
        const auto task = service->getDependencyVersion(std::move(args), reply.callbacks());
        if (!reply.finish(api, task, interaction)) return ApiResult::failure(reply.error);
        if (!reply.data.fileId.isValid()) return ApiResult::failure("No matching dependency version was found.", 2);
        return ApiResult::success(versionJson(reply.data));
    }
    ResourceAPI::VersionSearchArgs args;
    args.pack = pack;
    args.resourceType = kinds.value(kind);
    // LunaPost can omit compatible versions when v2 query filters are sent.
    // Apply the filters to the returned version data below.
    if (source != "lunapost") {
        args.mcVersions = filters.versions;
        args.loaders = filters.loaders;
        args.pluginLoaders = filters.plugins;
    }
    args.includeChangelog = p.value("includeChangelog").toBool();
    args.includeRestricted = true;
    Reply<QList<PackVersion>> reply;
    const auto task = service->getProjectVersions(std::move(args), reply.callbacks());
    if (!reply.finish(api, task, interaction)) return ApiResult::failure(reply.error);
    QJsonArray versions;
    std::optional<PackVersion> selected;
    for (const auto& version : reply.data) {
        if (filters.versions && !version.mcVersion.contains(p.value("minecraftVersion").toString())) continue;
        if (filters.loaders && *filters.loaders && !(version.loaders & *filters.loaders)) continue;
        if (filters.plugins && *filters.plugins && !(version.pluginLoaders & *filters.plugins)) continue;
        versions.append(versionJson(version));
        if (version.fileId.toString() == p.value("versionId").toString()) selected = version;
    }
    if (operation == "resource.versions") return ApiResult::success(versions);
    if (!selected) return ApiResult::failure("The selected version was not found or does not match the filters.", 2);
    const auto instance = APPLICATION->instances()->getInstanceByIdOrUuid(p.value("instance").toString());
    if (!instance) return ApiResult::failure("Instance ID not found.", 2);
    const auto instanceId = instance->id();
    const auto instanceReference = LauncherApiModel::InstanceObject::referenceFor(instance);
    const bool runningResourceWarning = instance->isRunning() && (kind == "resourcepacks" || kind == "texturepacks" || kind == "shaderpacks");
    if (instance->isRunning() && !runningResourceWarning)
        return ApiResult::failure("Stop the instance before installing resources.", 2);
    const auto name = selected->fileName;
    if (!safeFilename(name)) return ApiResult::failure("Provider returned an unsafe filename.", 2);
    const QUrl url(selected->downloadUrl);
    if (!selected->downloadUrl.isEmpty() && (!url.isValid() || (url.scheme() != "https" && url.scheme() != "http"))) return ApiResult::failure("Invalid download URL.", 2);
    if (kind == "worlds") {
        if (!dynamic_cast<MinecraftInstance*>(instance))
            return ApiResult::failure("Select a Minecraft client instance for the world.", 2);
        if (!name.endsWith(".zip", Qt::CaseInsensitive))
            return ApiResult::failure("World downloads must be ZIP archives.", 2);
        auto staging = std::make_shared<QTemporaryDir>();
        if (!staging->isValid())
            return ApiResult::failure("Could not create a world download directory.");
        auto staged = std::make_shared<ResourceFolderModel>(QDir(staging->path()), instance, true, true);
        QString error;
        if (!downloadResource(api, pack, *selected, staged.get(), interaction, error, false, staged))
            return ApiResult::failure(error);
        auto importWorld = [&api, &interaction, staging, instanceReference, name, replace = p.value("replace").toBool()] {
            if (api.isCancellationRequested()) return ApiResult::failure("The task was cancelled.");
            return api.execute("instance.world.import", { { "instance", instanceReference },
                { "source", staging->filePath(name) }, { "replace", replace } }, interaction);
        };
        if (!api.deferInstall) return importWorld();
        api.installResult = importWorld;
        return ApiResult::success();
    }
    const auto model = resourceModel(instance, kind, p.value("world").toString());
    if (!model) return ApiResult::failure("This resource kind cannot be installed into this instance. Use instance.import for modpacks.", 2);
    if (QFileInfo::exists(model->dir().absoluteFilePath(name)) && !p.value("replace").toBool())
        return ApiResult::failure("File already exists; set replace=true to replace it.", 2);
    QString error;
    if (!downloadResource(api, pack, *selected, model.get(), interaction, error, true, model, p.value("replace").toBool())) return ApiResult::failure(error);
    // ResourceFolderModel watches this directory; avoid starting a second
    // asynchronous refresh while a headless sidecar may be shutting down.
    auto result = versionJson(*selected);
    result.insert("instance", instanceId);
    result.insert("instanceReference", instanceReference);
    result.insert("path", model->dir().absoluteFilePath(name));
    result.insert("dependenciesInstalled", false);
    if (runningResourceWarning)
        result.insert("warning", "The instance is running. Reload the resource pack or shader list after installation.");
    return ApiResult::success(result);
}

// Plans contain immutable provider results. Callers select item IDs, never URLs.
struct UpdateItem {
    QString id, oldName, indexName;
    QByteArray fileHash, indexHash;
    Pack::Ptr pack;
    PackVersion version;
    bool disabled = false;
    QString destination() const { return version.fileName + (disabled ? ".disabled" : ""); }
};
struct UpdatePlan {
    QString id, instance, instanceReference, kind, world, root, indexRoot;
    QPointer<BaseInstance> target;

    bool stillCurrent() const
    {
        return target && APPLICATION->instances()->getInstanceByIdOrUuid(instanceReference) == target.data();
    }

    QDateTime expires;
    QList<UpdateItem> items;
};
struct UpdatePlans {
    QHash<QString, UpdatePlan> plans;
    void prune()
    {
        const auto now = QDateTime::currentDateTimeUtc();
        for (auto it = plans.begin(); it != plans.end();) {
            if (it->expires <= now) it = plans.erase(it);
            else ++it;
        }
    }
};

QByteArray fingerprint(LauncherApi& api, const QString& path)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const auto bytes = file.read(1024 * 1024);
        if (bytes.isEmpty() && file.error() != QFileDevice::NoError) return {};
        hash.addData(bytes);
        QCoreApplication::processEvents();
        if (api.isCancellationRequested()) return {};
    }
    return hash.result();
}

// Use detached resources: a model rescan can replace its rows during network I/O.
QJsonObject resolveModMetadata(LauncherApi& api, const QJsonObject& p, UserInteraction& interaction)
{
    using Provider = ModPlatform::ResourceProvider;
    const auto source = p.value("provider").toString();
    const auto files = p.value("files").toArray();
    if ((source != "modrinth" && source != "curseforge") || files.isEmpty())
        return ApiResult::failure("Expected modrinth or curseforge and at least one mod file.", 2);
    const auto ref = p.value("instance").toString();
    QPointer<BaseInstance> target = APPLICATION->instances()->getInstanceByIdOrUuid(ref);
    if (!target || target->isRunning()) return ApiResult::failure("Instance missing or running.", 2);
    const auto model = resourceModel(target.data(), "mods");
    if (!model) return ApiResult::failure("Mod directory unavailable.", 2);
    const auto root = model->dir().canonicalPath();
    const auto index = model->indexDir();
    const auto current = [&] {
        return target && !target->isRunning() && APPLICATION->instances()->getInstanceByIdOrUuid(ref) == target.data() &&
               !root.isEmpty() && model->dir().canonicalPath() == root && index.canonicalPath() == root + "/.index";
    };
    QMap<QString, std::shared_ptr<Resource>> pending;
    QMap<QString, QByteArray> hashes;
    for (const auto& value : files) {
        const auto name = value.toString();
        const QFileInfo file(model->dir(), name);
        if (!safeFilename(name) || pending.contains(name) || !file.isFile() || file.isSymLink() || file.canonicalPath() != root ||
            !QRegularExpression(R"(\.(jar|zip|litemod)(\.disabled)?$)", QRegularExpression::CaseInsensitiveOption).match(name).hasMatch())
            return ApiResult::failure("Invalid or missing mod file.", 2);
        const auto alternate = name.endsWith(".disabled") ? name.chopped(9) : name + ".disabled";
        if (QFileInfo::exists(model->dir().filePath(alternate)))
            return ApiResult::failure("Both enabled and disabled copies exist: " + name, 2);
        pending.insert(name, std::make_shared<Resource>(file));
        hashes.insert(name, fingerprint(api, file.absoluteFilePath()));
        if (hashes.value(name).isEmpty()) return ApiResult::failure("Could not read mod file.");
    }
    if (!index.mkpath(".") || !current()) return ApiResult::failure("Invalid mod index directory.", 2);
    QSet<QString> indexed, projects;
    const auto readIndex = [&] {
        for (const auto& entry : index.entryInfoList({ "*.pw.toml" }, QDir::Files | QDir::NoSymLinks)) {
            const auto meta = Metadata::get(index, entry.fileName());
            if (!meta.isValid()) continue;
            indexed.insert(meta.filename);
            projects.insert(QString::fromLatin1(ModPlatform::ProviderCapabilities::name(meta.provider)) + ':' + meta.project_id.toString());
        }
    };
    readIndex();
    for (const auto& resource : pending)
        if (indexed.contains(resource->getOriginalFileName())) return ApiResult::failure("Mod already indexed. Refresh and retry.", 2);

    QJsonArray resolved;
    const auto primary = source == "modrinth" ? Provider::MODRINTH : Provider::FLAME;
    for (auto provider : { primary, primary == Provider::MODRINTH ? Provider::FLAME : Provider::MODRINTH }) {
        if (pending.isEmpty() || (provider != primary && !p.value("fallback").toBool(true))) break;
        if (!current() || api.isCancellationRequested()) return ApiResult::failure("Metadata lookup interrupted.");
        // Keep provider writes away from existing (possibly locked) project indexes.
        QTemporaryDir stage(index.filePath(".metadata-XXXXXX"));
        if (!stage.isValid()) return ApiResult::failure(stage.errorString());
        QList<Resource*> batch;
        for (const auto& resource : pending) batch.append(resource.get());
        EnsureMetadataTask lookup(batch, QDir(stage.path()), provider);
        QString error;
        if (auto hashing = lookup.getHashingTask()) wait(api, hashing, interaction, error);
        if (api.isCancellationRequested()) return ApiResult::failure("Metadata lookup cancelled.");
        wait(api, &lookup, interaction, error);
        QSet<QString> verified;
        for (auto* resource : batch) {
            const auto meta = resource->metadata();
            if (!meta || meta->provider != provider || !safeFilename(meta->slug) || meta->filename != resource->getOriginalFileName()) continue;
            const auto name = resource->fileinfo().fileName();
            const auto path = resource->fileinfo().absoluteFilePath();
            if (fingerprint(api, path) != hashes.value(name) || !current() || api.isCancellationRequested())
                return ApiResult::failure("Mod or instance changed during metadata lookup.");
            verified.insert(name);
        }
        if (!current() || api.isCancellationRequested()) return ApiResult::failure("Metadata lookup interrupted.");
        const auto guard = Metadata::beginIndexReplacement();
        readIndex();
        for (const auto& entry : QDir(stage.path()).entryInfoList({ "*.pw.toml" }, QDir::Files | QDir::NoSymLinks)) {
            const auto meta = Metadata::get(QDir(stage.path()), entry.fileName());
            const auto key = QString::fromLatin1(ModPlatform::ProviderCapabilities::name(provider)) + ':' + meta.project_id.toString();
            const auto name = pending.contains(meta.filename) ? meta.filename : meta.filename + ".disabled";
            const auto resource = pending.value(name);
            if (!verified.contains(name) || !resource || !resource->metadata() || !meta.isValid() || meta.provider != provider ||
                resource->metadata()->provider != provider || resource->metadata()->project_id != meta.project_id ||
                !safeFilename(entry.fileName()) || indexed.contains(meta.filename) || projects.contains(key)) continue;
            if (!QFile::rename(entry.absoluteFilePath(), index.filePath(entry.fileName()))) continue;
            projects.insert(key);
            indexed.insert(meta.filename);
            resolved.append(name);
            pending.remove(name);
        }
    }
    if (!resolved.isEmpty()) model->update();
    return ApiResult::success(QJsonObject{ { "resolved", resolved }, { "unresolved", QJsonArray::fromStringList(pending.keys()) } });
}

QJsonObject checkUpdates(LauncherApi& api, UpdatePlans& state, QJsonObject p, UserInteraction& interaction)
{
    state.prune();
    if (state.plans.size() >= 16) return ApiResult::failure("Discard an existing update plan before creating another (limit 16).", 2);
    const auto instance = APPLICATION->instances()->getInstanceByIdOrUuid(p.value("instance").toString());
    if (!instance) return ApiResult::failure("Instance ID not found.", 2);
    const auto kind = p.value("kind").toString();
    const auto model = resourceModel(instance, kind, p.value("world").toString());
    if (!model) return ApiResult::failure("This resource kind is unavailable for the instance.", 2);
    if (const auto client = dynamic_cast<MinecraftInstance*>(instance)) {
        const auto profile = client->getPackProfile();
        if (!p.contains("minecraftVersion")) p.insert("minecraftVersion", profile->getComponentVersion("net.minecraft"));
        if (kind == "mods" && !p.contains("loaders")) p.insert("loaders", flagNames(profile->getModLoaders().value_or(ModPlatform::ModLoaderTypes{}), modLoaders()));
    } else if (const auto server = dynamic_cast<ServerInstance*>(instance)) {
        if (!p.contains("minecraftVersion")) p.insert("minecraftVersion", server->getMinecraftVersion());
        if (kind == "mods" && !p.contains("loaders")) p.insert("loaders", flagNames(server->getModLoaderTypes(), modLoaders()));
        if (kind == "plugins" && !p.contains("pluginLoaders")) p.insert("pluginLoaders", flagNames(server->getPluginLoaderTypes(), pluginLoaders()));
    }
    Filters filters;
    if (!filters.parse(p)) return ApiResult::failure("Set a valid Minecraft version and loader filters before checking updates.", 2);
    auto releases = ModPlatform::IndexedVersionType::normalizeReleaseTypes(
        Json::toStringList(APPLICATION->settings()->get("ModUpdateReleaseTypes").toString()));
    if (p.contains("releaseTypes")) {
        if (!p.value("releaseTypes").isArray()) return ApiResult::failure("Release types must be an array.", 2);
        releases.clear();
        for (const auto& value : p.value("releaseTypes").toArray()) {
            const auto type = value.toString();
            if (type != "release" && type != "beta" && type != "alpha") return ApiResult::failure("Unknown release type.", 2);
            releases.append(type);
        }
    }
    const bool hasFileFilter = p.contains("files");
    QSet<QString> requestedFiles;
    if (hasFileFilter) {
        if (!p.value("files").isArray()) return ApiResult::failure("Files must be an array.", 2);
        for (const auto& value : p.value("files").toArray()) {
            const auto name = value.toString().trimmed();
            if (name.isEmpty()) continue;
            if (!safeFilename(name)) return ApiResult::failure("Invalid resource filename in files filter.", 2);
            requestedFiles.insert(name);
        }
    }
    const auto matchesRequested = [&](const QString& name) {
        if (!hasFileFilter) return true;
        if (requestedFiles.contains(name)) return true;
        return name.endsWith(".disabled") ? requestedFiles.contains(name.chopped(9)) : requestedFiles.contains(name + ".disabled");
    };
    const auto entries = model->indexDir().entryInfoList({ "*.pw.toml" }, QDir::Files, QDir::Name);
    UpdatePlan plan;
    plan.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    plan.target = instance;
    plan.instance = instance->id();
    plan.instanceReference = LauncherApiModel::InstanceObject::referenceFor(instance);
    plan.kind = kind;
    plan.world = p.value("world").toString();
    plan.root = QFileInfo(model->dir().absolutePath()).canonicalFilePath();
    plan.indexRoot = QFileInfo(model->indexDir().absolutePath()).canonicalFilePath();
    // Shader packs keep their Packwiz indexes beside the archives, not in .index.
    const bool inlineIndex = model->indexDir().absolutePath() == model->dir().absolutePath();
    const auto expectedIndex = inlineIndex ? plan.root : plan.root + "/.index";
    if (!entries.isEmpty() && (plan.root.isEmpty() || plan.indexRoot != expectedIndex))
        return ApiResult::failure("The resource index must be inside the resource directory.", 2);
    QJsonArray updates, skipped;
    QSet<QString> indexedFiles, projects;
    for (const auto& entry : entries) {
        if (inlineIndex)
            indexedFiles.insert(entry.fileName());
        QCoreApplication::processEvents();
        if (api.isCancellationRequested()) return ApiResult::failure("Update check cancelled; no plan was created.");
        const auto skip = [&](const QString& reason) { skipped.append(QJsonObject{ { "index", entry.fileName() }, { "reason", reason } }); };
        const auto indexHash = fingerprint(api, entry.absoluteFilePath());
        if (indexHash.isEmpty()) { skip("missing-or-unreadable-file"); continue; }
        const auto meta = Metadata::get(model->indexDir(), entry.fileName());
        if (!meta.isValid() || !safeFilename(meta.filename) || !safeFilename(meta.slug) || entry.isSymLink()) { skip("invalid-metadata"); continue; }
        const auto source = meta.provider == ModPlatform::ResourceProvider::LUNAPOST ? QString("lunapost") :
                            meta.provider == ModPlatform::ResourceProvider::MODRINTH ? QString("modrinth") :
                            meta.provider == ModPlatform::ResourceProvider::FLAME ? QString("curseforge") : QString();
        if (source.isEmpty() || !supportedKinds(source).contains(kind)) { skip("unsupported-provider-or-kind"); continue; }
        if (!projectIdValid(meta.project_id.toString(), source)) { skip("invalid-project-id"); continue; }
        const auto key = source + ':' + meta.project_id.toString();
        if (projects.contains(key)) return ApiResult::failure("Duplicate project metadata; repair the resource index before checking updates.", 2);
        projects.insert(key);
        UpdateItem item;
        item.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        item.oldName = meta.filename;
        if (QFileInfo::exists(model->dir().filePath(item.oldName)) && QFileInfo::exists(model->dir().filePath(item.oldName + ".disabled"))) {
            skip("both-enabled-and-disabled-files-exist"); continue;
        }
        if (!QFileInfo::exists(model->dir().filePath(item.oldName))) item.oldName += ".disabled";
        if (hasFileFilter && !matchesRequested(item.oldName) && !matchesRequested(meta.filename)) {
            indexedFiles.insert(item.oldName);
            continue;
        }
        if (meta.lockUpdate) {
            indexedFiles.insert(item.oldName);
            skip("update-locked");
            continue;
        }
        item.disabled = item.oldName.endsWith(".disabled");
        indexedFiles.insert(item.oldName);
        item.indexName = entry.fileName();
        item.fileHash = fingerprint(api, model->dir().filePath(item.oldName));
        if (item.fileHash.isEmpty()) { skip("missing-or-unreadable-file"); continue; }
        // Hashing the archive can dispatch events that replace the index.
        if (fingerprint(api, entry.absoluteFilePath()) != indexHash) { skip("metadata-changed-during-check"); continue; }
        item.indexHash = indexHash;
        item.pack = std::make_shared<Pack>();
        item.pack->addonId = meta.project_id;
        item.pack->provider = meta.provider;
        item.pack->name = meta.name;
        item.pack->slug = meta.slug;
        item.pack->side = meta.side;
        auto service = provider(source);
        ResourceAPI::VersionSearchArgs args;
        args.pack = item.pack;
        args.resourceType = kinds.value(kind);
        if (source != "lunapost") {
            args.mcVersions = filters.versions;
            args.loaders = filters.loaders;
            args.pluginLoaders = filters.plugins;
        }
        args.includeRestricted = true;
        Reply<QList<PackVersion>> reply;
        interaction.status(QString("Checking resource updates: %1").arg(meta.name));
        if (!reply.finish(api, service->getProjectVersions(std::move(args), reply.callbacks()), interaction)) { skip(reply.error); continue; }
        if (meta.provider == ModPlatform::ResourceProvider::FLAME) {
            reply.data.removeIf([&](const auto& version) { return version.addonId.toString() != meta.project_id.toString(); });
        }
        QDateTime currentDate;
        for (const auto& version : reply.data)
            if (version.fileId.toString() == meta.file_id.toString()) currentDate = QDateTime::fromString(version.date, Qt::ISODate);
        if (!currentDate.isValid()) { skip("current-version-not-in-results"); continue; }
        QDateTime newest = currentDate;
        for (const auto& version : reply.data) {
            const auto date = QDateTime::fromString(version.date, Qt::ISODate);
            if (!date.isValid() || date <= newest || (!releases.isEmpty() && !releases.contains(version.version_type.toString()))) continue;
            if (!version.mcVersion.contains(p.value("minecraftVersion").toString())) continue;
            if (filters.loaders && !(version.loaders & *filters.loaders)) continue;
            if (filters.plugins && !(version.pluginLoaders & *filters.plugins)) continue;
            const QUrl url(version.downloadUrl);
            if (!safeFilename(version.fileName) || version.fileName.endsWith(".disabled") ||
                (!version.downloadUrl.isEmpty() && (!url.isValid() || (url.scheme() != "https" && url.scheme() != "http"))) ||
                (version.downloadUrl.isEmpty() && meta.provider != ModPlatform::ResourceProvider::FLAME)) continue;
            newest = date;
            item.version = version;
        }
        if (newest == currentDate) { skip("up-to-date"); continue; }
        plan.items.append(item);
        updates.append(QJsonObject{ { "itemId", item.id }, { "provider", source }, { "projectId", meta.project_id.toString() },
            { "name", meta.name }, { "fileName", item.oldName }, { "enabled", !item.disabled }, { "currentVersionId", meta.file_id.toString() },
            { "currentVersion", meta.version_number }, { "target", versionJson(item.version) } });
    }
    if (api.isCancellationRequested()) return ApiResult::failure("Update check cancelled; no plan was created.");
    for (const auto& file : model->dir().entryInfoList(QDir::Files, QDir::Name)) {
        if (hasFileFilter && !matchesRequested(file.fileName())) continue;
        if (!indexedFiles.contains(file.fileName())) skipped.append(QJsonObject{ { "fileName", file.fileName() }, { "reason", "no-supported-metadata" } });
    }
    plan.expires = QDateTime::currentDateTimeUtc().addSecs(600);
    state.plans.insert(plan.id, plan);
    return ApiResult::success(QJsonObject{ { "planId", plan.id }, { "instance", plan.instance }, { "instanceReference", plan.instanceReference }, { "kind", kind },
        { "expiresAt", plan.expires.toString(Qt::ISODate) }, { "filters", p }, { "updates", updates }, { "skipped", skipped },
        { "dependenciesInstalled", false } });
}

QString validateUpdate(LauncherApi& api, const UpdatePlan& plan, const UpdateItem& item, ResourceFolderModel& model)
{
    if (!plan.stillCurrent() || plan.target->isRunning()) return "The instance is missing or running.";
    if (QFileInfo(model.dir().absolutePath()).canonicalFilePath() != plan.root ||
        QFileInfo(model.indexDir().absolutePath()).canonicalFilePath() != plan.indexRoot) return "Resource directories changed since the update check.";
    if (fingerprint(api, model.dir().filePath(item.oldName)) != item.fileHash ||
        fingerprint(api, model.indexDir().filePath(item.indexName)) != item.indexHash) return "Resource or metadata changed since the update check.";
    // Fingerprinting processes events: recheck both the live target and its lock.
    if (!plan.stillCurrent() || plan.target->isRunning()) return "The instance changed during the update check.";
    const auto current = Metadata::get(model.indexDir(), item.indexName);
    if (!current.isValid()) return "Resource metadata is no longer available.";
    if (current.lockUpdate) return "Resource updates are locked.";
    const auto alternate = item.disabled ? item.oldName.chopped(9) : item.oldName + ".disabled";
    if (!QFileInfo(model.dir().filePath(item.oldName)).isFile() || QFileInfo::exists(model.dir().filePath(alternate)))
        return "Resource enable state changed since the update check.";
    // Check enabled and disabled names so an update cannot accidentally load both.
    for (const auto& name : { item.version.fileName, item.version.fileName + ".disabled" })
        if (name != item.oldName && QFileInfo::exists(model.dir().filePath(name))) return "An unrelated resource occupies the destination filename.";
    return {};
}

QJsonObject applyUpdates(LauncherApi& api, UpdatePlans& state, const QJsonObject& p, UserInteraction& interaction)
{
    state.prune();
    const auto id = p.value("planId").toString();
    if (!state.plans.contains(id)) return ApiResult::failure("Update plan not found or expired; check again.", 2);
    const auto plan = state.plans.value(id);
    QSet<QString> selection;
    for (const auto& value : p.value("items").toArray()) {
        if (selection.contains(value.toString())) return ApiResult::failure("Duplicate update item ID.", 2);
        selection.insert(value.toString());
    }
    if (selection.isEmpty() || selection.size() > plan.items.size()) return ApiResult::failure("Select one or more items from the plan.", 2);
    QList<UpdateItem> items;
    QSet<QString> destinations;
    for (const auto& item : plan.items) {
        if (!selection.remove(item.id)) continue;
        const auto destination = item.version.fileName.toCaseFolded();
        if (destinations.contains(destination)) return ApiResult::failure("Selected updates have conflicting filenames.", 2);
        destinations.insert(destination);
        items.append(item);
    }
    if (!selection.isEmpty()) return ApiResult::failure("Unknown update item ID.", 2);
    if (!plan.stillCurrent()) return ApiResult::failure("The update target changed; check again.", 2);
    // Apply takes a plan ID, not a caller-supplied instance. Acquire the same
    // lease as direct resource writes using the identity captured by check.
    auto& shared = InstanceCollaboration::instance();
    QString access;
    const auto denied = shared.begin(api.sessionId(), "resource.updates.apply", { { "instance", plan.instanceReference } }, access);
    if (!denied.isEmpty()) return denied;
    bool changed = false;
    const auto lease = qScopeGuard([&] { shared.end(access, changed); });
    const auto instance = plan.target.data();
    const auto model = resourceModel(instance, plan.kind, plan.world);
    if (!model) return ApiResult::failure("The instance or resource directory is unavailable.", 2);
    for (const auto& item : items) {
        const auto error = validateUpdate(api, plan, item, *model);
        if (!error.isEmpty()) return ApiResult::failure(error, 2);
    }
    if (api.isCancellationRequested()) return ApiResult::failure("Update cancelled before execution.");
    state.plans.remove(id); // Single use once execution begins; preflight failures leave it intact.
    QJsonArray results;
    bool complete = true;
    for (const auto& item : items) {
        QJsonObject result{ { "itemId", item.id }, { "versionId", item.version.fileId.toString() } };
        QString error;
        bool installed = false;
        if (!api.isCancellationRequested())
            error = validateUpdate(api, plan, item, *model);
        if (error.isEmpty() && !api.isCancellationRequested()) {
            QTemporaryDir staging(QDir(plan.root).filePath(".api-update-XXXXXX"));
            if (!staging.isValid()) error = "Could not create a resource staging directory.";
            else {
                ResourceFolderModel staged(QDir(staging.path()), instance, true, true);
                if (downloadResource(api, item.pack, item.version, &staged, interaction, error)) {
                    error = validateUpdate(api, plan, item, *model);
                    const auto indexes = staged.indexDir().entryList({ "*.pw.toml" }, QDir::Files);
                    QFile index(indexes.size() == 1 ? staged.indexDir().filePath(indexes.first()) : QString());
                    if (error.isEmpty() && !index.open(QIODevice::ReadOnly)) error = "Downloaded resource index is missing.";
                    if (error.isEmpty() && !api.isCancellationRequested()) {
                        const auto content = index.readAll();
                        const auto oldPath = model->dir().filePath(item.oldName);
                        const auto destination = model->dir().filePath(item.destination());
                        const auto backup = QDir(staging.path()).filePath("original.backup");
                        const auto indexPath = model->indexDir().filePath(item.indexName);
                        const auto guard = Metadata::beginIndexReplacement();
                        // A lock change may have won the race after validateUpdate. Do not pump events here.
                        QFile original(indexPath);
                        QCryptographicHash digest(QCryptographicHash::Sha256);
                        const QFileInfo info(indexPath);
                        const bool unchanged = info.isFile() && !info.isSymLink() && info.canonicalPath() == plan.indexRoot &&
                                               original.open(QIODevice::ReadOnly) && digest.addData(&original) &&
                                               original.error() == QFileDevice::NoError && digest.result() == item.indexHash;
                        original.close();
                        QSaveFile targetIndex(indexPath);
                        if (!unchanged) error = "Resource metadata changed before installation.";
                        else if (content.isEmpty() || index.error() != QFileDevice::NoError || !targetIndex.open(QIODevice::WriteOnly) ||
                                 targetIndex.write(content) != content.size())
                            error = "Could not prepare the updated resource index.";
                        else if (!QFile::rename(oldPath, backup)) error = "Could not move the original resource to its backup.";
                        else {
                            const auto moved = QFile::rename(staged.dir().filePath(item.version.fileName), destination);
                            installed = moved && targetIndex.commit();
                            if (!installed) {
                                error = "Could not install the update; restoring the original resource.";
                                const bool removed = !moved || QFile::remove(destination);
                                if (!removed || !QFile::rename(backup, oldPath)) {
                                    staging.setAutoRemove(false);
                                    result.insert("recoveryDirectory", staging.path());
                                    error += " Restore failed; the original is preserved in recoveryDirectory/original.backup.";
                                }
                            }
                        }
                    }
                }
            }
        }
        const auto status = installed ? "updated" : api.isCancellationRequested() ? "cancelled" : "failed";
        result.insert("status", status);
        result.insert("enabled", !item.disabled);
        if (!error.isEmpty()) result.insert("error", error);
        if (installed) {
            changed = true;
            result.insert("path", model->dir().filePath(item.destination()));
            if (plan.kind == "shaderpacks") {
                const auto oldConfig = model->dir().filePath((item.disabled ? item.oldName.chopped(9) : item.oldName) + ".txt");
                const auto newConfig = model->dir().filePath(item.version.fileName + ".txt");
                if (oldConfig != newConfig && QFileInfo::exists(oldConfig) && !QFileInfo::exists(newConfig) && !QFile::rename(oldConfig, newConfig))
                    result.insert("warning", "The shader configuration could not be renamed.");
            }
        } else complete = false;
        results.append(result);
    }
    // The directory watcher will refresh the model after the atomic replacement.
    return ApiResult::success(QJsonObject{ { "planId", id }, { "complete", complete }, { "results", results },
        { "cancelled", api.isCancellationRequested() }, { "dependenciesInstalled", false } });
}

bool loadMetadata(LauncherApi& api, Meta::BaseEntity& entity, bool offline, UserInteraction& interaction, QString& error, bool forceReload)
{
    if (!offline) return wait(api, entity.loadTask(Net::Mode::Online, forceReload), interaction, error);
    // Upstream's Offline task may fetch missing files. The API's offline flag
    // explicitly promises no network access, including when a cache is missing.
    QFile file(QDir("meta").filePath(entity.localFilename()));
    if (!file.open(QIODevice::ReadOnly)) { error = "Offline metadata file not found: " + entity.localFilename(); return false; }
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) { error = "Invalid offline metadata JSON."; return false; }
    if (const auto parsed = entity.parse(document.object()); !parsed) {
        error = parsed.error();
        return false;
    }
    entity.setLoadStatus(Meta::BaseEntity::LoadStatus::Local);
    return true;
}

QJsonObject metadata(LauncherApi& api, const QJsonObject& p, UserInteraction& interaction, bool catalog)
{
    auto index = APPLICATION->metadataIndex();
    QString error;
    const auto offline = p.value("offline").toBool();
    const bool forceReload = !offline && p.value("forceReload").toBool();
    if (catalog) {
        if (!loadMetadata(api, *index, offline, interaction, error, forceReload)) return ApiResult::failure(error);
        QJsonArray entries;
        for (const auto& list : index->lists()) entries.append(QJsonObject{ { "uid", list->uid() }, { "name", list->name() } });
        return ApiResult::success(entries);
    }
    const auto uid = p.value("uid").toString();
    if (!identifier(uid)) return ApiResult::failure("Invalid component UID.", 2);
    const auto parentVersion = p.value("minecraftVersion").toString();
    if (!parentVersion.isEmpty() && !identifier(parentVersion)) return ApiResult::failure("Invalid Minecraft version.", 2);
    // The index is the authoritative source for the component list and its
    // checksum.  Resolve it before taking the VersionList pointer: taking the
    // pointer first creates a new empty list which is not replaced when the
    // index is merged.  That left the Web UI with a successful
    // `{ versions: [] }` response on a fresh data directory even though the
    // metadata endpoint had a complete list.
    const auto* provider = Meta::findProviderForUid(uid);
    if (!provider) {
        if (!loadMetadata(api, *index, offline, interaction, error, forceReload)) return ApiResult::failure(error);
    }
    auto list = index->get(uid);
    if (provider && !offline) {
        if (!wait(api, list->getLoadTask(forceReload), interaction, error)) return ApiResult::failure(error);
    } else if (!loadMetadata(api, *list, offline, interaction, error, forceReload)) {
        return ApiResult::failure(error);
    }
    QJsonArray versions;
    for (const auto& version : list->versions()) {
        QJsonArray requirements;
        bool matches = true;
        for (const auto& requirement : version->requiredSet()) {
            requirements.append(QJsonObject{ { "uid", requirement.uid }, { "equals", requirement.equalsVersion }, { "suggests", requirement.suggests } });
            if (!parentVersion.isEmpty() && requirement.uid == "net.minecraft" && !requirement.equalsVersion.isEmpty() &&
                requirement.equalsVersion != parentVersion) matches = false;
        }
        if (matches) versions.append(QJsonObject{ { "version", version->version() }, { "type", version->type() },
            { "time", version->time().toString(Qt::ISODate) }, { "recommended", version->isRecommended() }, { "requires", requirements } });
    }
    return ApiResult::success(QJsonObject{ { "uid", uid }, { "name", list->name() }, { "versions", versions } });
}
}  // namespace

void registerLauncherApiCatalogOperations(LauncherApi& api)
{
    api.registerOperation({ "java.catalog", "List Java providers supported by the GUI installer.", schema({}), "java" },
        [](const QJsonObject&, UserInteraction&) {
            return ApiResult::success(QJsonArray{ QJsonObject{ { "uid", "net.minecraft.java" }, { "name", "Mojang" } },
                QJsonObject{ { "uid", "net.adoptium.java" }, { "name", "Adoptium" } }, QJsonObject{ { "uid", "com.azul.java" }, { "name", "Azul Zulu" } },
                QJsonObject{ { "uid", "com.ibm.java" }, { "name", "IBM Semeru Open" } } });
        });
    api.registerOperation({ "java.versions", "Read downloadable Java packages for a provider version, including checksums and platform compatibility. Use component.versions to list provider versions.",
        schema({ { "uid", string("Java provider UID from java.catalog.") }, { "version", string("Provider version from component.versions.") },
            { "offline", boolean() }, { "forceReload", boolean() }, { "allPlatforms", boolean() } }, { "uid", "version" }), "java" },
        [&api](const QJsonObject& p, UserInteraction& interaction) {
            const auto uid = p.value("uid").toString(), version = p.value("version").toString();
            if (!QStringList{ "net.minecraft.java", "net.adoptium.java", "com.azul.java", "com.ibm.java" }.contains(uid) || !identifier(version))
                return ApiResult::failure("Invalid Java provider or version.", 2);
            const auto entity = APPLICATION->metadataIndex()->get(uid, version);
            QString error;
            if (!loadMetadata(api, *entity, p.value("offline").toBool(), interaction, error, p.value("forceReload").toBool())) return ApiResult::failure(error);
            if (!entity->data()) return ApiResult::failure("Java metadata has no runtime data.");
            QJsonArray result;
            const auto platform = SysInfo::getSupportedJavaArchitecture();
            for (const auto& runtime : entity->data()->runtimes) {
                if (!p.value("allPlatforms").toBool() && runtime->runtimeOS != platform) continue;
                result.append(QJsonObject{ { "name", runtime->m_name }, { "vendor", runtime->vendor }, { "version", runtime->version.toString() },
                    { "major", runtime->version.major() }, { "url", runtime->url }, { "runtimeOS", runtime->runtimeOS },
                    { "compatible", runtime->runtimeOS == platform }, { "downloadType", Java::downloadTypeToString(runtime->downloadType) },
                    { "checksumType", runtime->checksumType }, { "checksumHash", runtime->checksumHash },
                    { "packageType", runtime->packageType }, { "releaseTime", runtime->releaseTime.toString(Qt::ISODate) } });
            }
            return ApiResult::success(result);
        });
    using namespace ApiSupport;
    const auto plans = std::make_shared<UpdatePlans>();
    api.registerOperation({ "resource.metadata.resolve", "Match unindexed mod files by hash and add missing Packwiz indexes. Fallback defaults to true.",
        schema({ { "instance", string("Instance reference.") }, { "provider", string("modrinth or curseforge") },
                 { "files", strings() }, { "fallback", boolean() } }, { "instance", "provider", "files" }), "catalog", true },
        [&api](const QJsonObject& p, UserInteraction& i) { return resolveModMetadata(api, p, i); });
    api.registerOperation({ "resource.updates.check", "Check indexed resources and create a session update plan valid for ten minutes. Defaults to the launcher release-channel preference and instance compatibility filters. An explicit empty releaseTypes array allows all channels.",
        schema({ { "instance", string("Installed instance ID.") }, { "kind", string("mods, plugins, resourcepacks, shaderpacks, or datapacks.") },
            { "world", string("Optional world folder for datapacks.") }, { "minecraftVersion", string("Override the instance Minecraft version filter.") }, { "loaders", strings() },
            { "pluginLoaders", strings() }, { "releaseTypes", strings() }, { "files", strings() } }, { "instance", "kind" }), "catalog" },
        [&api, plans](const QJsonObject& p, UserInteraction& i) { return checkUpdates(api, *plans, p, i); });
    api.registerOperation({ "resource.updates.apply", "Apply selected plan items after stale-file checks, preserving disabled state. Inspect complete and per-item results; this is not a batch transaction.",
        schema({ { "planId", string("Session update plan ID.") }, { "items", strings() } }, { "planId", "items" }), "catalog", true },
        [&api, plans](const QJsonObject& p, UserInteraction& i) { return applyUpdates(api, *plans, p, i); });
    api.registerOperation({ "resource.updates.discard", "Discard a session update plan.", schema({ { "planId", string("Session update plan ID.") } }, { "planId" }), "catalog" },
        [plans](const QJsonObject& p, UserInteraction&) {
            plans->prune();
            return ApiResult::success(QJsonObject{ { "removed", plans->plans.remove(p.value("planId").toString()) != 0 } });
        });
    api.registerOperation({ "resource.providers", "List remote resource providers, resource kinds and sorting methods.", schema({}), "catalog" },
        [](const QJsonObject&, UserInteraction&) {
            QJsonArray result;
            QStringList names{ "modrinth", "curseforge", "hangar", "lunapost" };
            for (const auto& js : JSAPIManager::instance().getOrderedAPIs()) names.append("js:" + js->getMetadata().id);
            for (const auto& name : names) {
                const auto service = provider(name);
                QJsonArray sorts;
                for (const auto& sort : service->getSortingMethods()) sorts.append(QJsonObject{ { "id", sort.name }, { "name", sort.readable_name } });
                QJsonObject entry{ { "id", name }, { "kinds", QJsonArray::fromStringList(supportedKinds(name)) }, { "sorts", sorts },
                    { "dependencyResolution", name != "hangar" && name != "lunapost" }, { "minecraftSearchFilter", name != "hangar" } };
                if (name.startsWith("js:")) {
                    const auto js = JSAPIManager::instance().getAPIById(name.mid(3));
                    if (js) {
                        const auto& metadata = js->getMetadata();
                        entry.insert("name", metadata.displayName.isEmpty() ? metadata.id : metadata.displayName);
                        entry.insert("description", metadata.description);
                        entry.insert("platform", metadata.provider.toLower());
                        entry.insert("homepage", metadata.homepage);
                        entry.insert("icon", metadata.icon);
                        entry.insert("dependencyResolution", false);
                        entry.insert("minecraftSearchFilter", true);
                    }
                }
                result.append(entry);
            }
            return ApiResult::success(result);
        });
    api.registerOperation({ "resource.providers.reload", "Reload installed JavaScript resource providers.", schema({}), "catalog", true },
        [](const QJsonObject&, UserInteraction&) { JSAPIManager::instance().reloadAll(); return ApiResult::success(); });
    api.registerOperation({ "resource.library-patches", "Inspect merged JSON5 library download patches and configuration errors.", schema({}), "catalog" },
        [](const QJsonObject&, UserInteraction&) { return ApiResult::success(LibraryDownloadPatches::status()); });
    api.registerOperation({ "resource.library-patches.open", "Open the shipped or user overlay library download patch file.",
                           schema({{"overlay", QJsonObject{{"type", "boolean"}}}}), "catalog" },
        [](const QJsonObject& parameters, UserInteraction&) {
            QString error;
            if (!LibraryDownloadPatches::openFile(parameters.value("overlay").toBool(true), error)) return ApiResult::failure(error);
            return ApiResult::success(LibraryDownloadPatches::status());
        });
    api.registerOperation({ "resource.mirrors", "List JavaScript mirror rules and their effective enable/order state.", schema({}), "catalog" },
        [](const QJsonObject&, UserInteraction&) {
            QJsonArray result;
            for (const auto& js : JSAPIManager::instance().getOrderedAPIs(true)) {
                const auto& metadata = js->getMetadata();
                if (metadata.kind.compare(QStringLiteral("mirror"), Qt::CaseInsensitive) != 0)
                    continue;
                result.append(QJsonObject{ { "id", metadata.id },
                    { "name", metadata.displayName.isEmpty() ? metadata.id : metadata.displayName },
                    { "version", metadata.version }, { "enabled", JSAPIManager::instance().isApiEnabled(metadata.id) },
                    { "scriptEnabled", metadata.enabled }, { "priority", metadata.priority }, { "baseRule", metadata.baseRule },
                    { "categories", QJsonArray::fromStringList(metadata.categories) },
                    { "disabledCategories", QJsonArray::fromStringList(JSAPIManager::instance().disabledCategories(metadata.id)) },
                    { "order", JSAPIManager::instance().configuredOrder().indexOf(metadata.id) } });
            }
            return ApiResult::success(result);
        });
    api.registerOperation({ "resource.mirrors.configure", "Enable, disable, order and select resource categories for JavaScript mirror rules.",
        schema({ { "order", strings() }, { "disabled", strings() },
                 { "categoryDisabled", QJsonObject{ { "type", "object" }, { "additionalProperties", strings() } } } },
               { "order", "disabled" }), "catalog", true },
        [](const QJsonObject& p, UserInteraction&) {
            QStringList order;
            for (const auto& value : p.value("order").toArray()) order.append(value.toString());
            QStringList disabled;
            for (const auto& value : p.value("disabled").toArray()) disabled.append(value.toString());
            QHash<QString, QStringList> categoryDisabled;
            const auto object = p.value("categoryDisabled").toObject();
            for (auto it = object.begin(); it != object.end(); ++it) {
                QStringList categories;
                for (const auto& value : it.value().toArray()) categories.append(value.toString());
                categoryDisabled.insert(it.key(), categories);
            }
            JSAPIManager::instance().setConfiguration(order, disabled, categoryDisabled);
            return ApiResult::success();
        });
    api.registerOperation({ "resource.providers.open-directory", "Create and open the user JavaScript resource provider directory.", schema({}), "catalog", true },
        [](const QJsonObject&, UserInteraction&) {
            const auto path = QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("jsapi"));
            if (!QDir().mkpath(path)) return ApiResult::failure("Could not create the JavaScript provider directory.");
            QJsonArray copied;
            for (const auto& fileName : { QStringLiteral("MIRROR_TUTORIAL.md"), QStringLiteral("mirror-example.json"),
                                          QStringLiteral("mirror-example.js.txt"), QStringLiteral("README.md"),
                                          QStringLiteral("resource-api.d.ts") }) {
                const auto destination = QDir(path).filePath(fileName);
                if (QFileInfo::exists(destination)) continue;
                const auto source = LauncherResources::locateFile(QStringLiteral("jsapi/") + fileName);
                if (!source.isEmpty() && QFile::copy(source, destination)) copied.append(fileName);
            }
            if (!DesktopServices::openPath(path)) return ApiResult::failure("The desktop handler could not open the JavaScript provider directory.");
            return ApiResult::success(QJsonObject{ { "path", QDir(path).absolutePath() }, { "opened", true }, { "copied", copied } });
        });
    const QJsonObject common{ { "provider", string("Provider ID from resource.providers, including js:<id>.") }, { "kind", string("Resource kind from resource.providers.") },
        { "minecraftVersion", string("Optional Minecraft version filter.") }, { "loaders", strings() }, { "pluginLoaders", strings() } };
    auto search = common;
    search.insert("query", string("Search text."));
    search.insert("offset", QJsonObject{ { "type", "integer" }, { "minimum", 0 }, { "maximum", 100000 } });
    search.insert("sort", string("Sorting ID from resource.providers."));
    search.insert("openSource", boolean());
    api.registerOperation({ "resource.search", "Search remote resources; results use provider pages of 25 entries.", schema(search, { "provider", "kind" }), "catalog" },
        [&api](const QJsonObject& p, UserInteraction& i) { return browse(api, "resource.search", p, i); });
    auto searchV2 = common;
    searchV2.insert("query", string("Search text; MCMod titles are reverse-resolved when enabled."));
    searchV2.insert("providers", strings());
    searchV2.insert("offset", QJsonObject{ { "type", "integer" }, { "minimum", 0 }, { "maximum", 100000 } });
    searchV2.insert("sort", string("Optional provider sorting ID."));
    searchV2.insert("openSource", boolean());
    api.registerOperation({ "resource.search.v2", "Search and aggregate mod results from multiple providers, with MCMod key reverse lookup.",
                            schema(searchV2, { "kind" }), "catalog" },
        [&api](const QJsonObject& p, UserInteraction& i) { return searchAggregate(api, p, i); });
    auto project = common;
    project.insert("projectId", string("Provider project ID (Hangar accepts owner/project)."));
    project.insert("includeChangelog", boolean());
    for (const auto& name : { QString("resource.project"), QString("resource.versions") })
        api.registerOperation({ name, name == "resource.project" ? "Read a remote project." : "List matching versions with dependencies and download metadata.",
            schema(project, { "provider", "kind", "projectId" }), "catalog" },
            [&api, name](const QJsonObject& p, UserInteraction& i) { return browse(api, name, p, i); });
    project.insert("versionId", string("Provider version ID."));
    api.registerOperation({ "resource.resolve-dependency", "Resolve one dependency against a Minecraft version and loader filter.",
        schema(project, { "provider", "kind", "projectId", "minecraftVersion" }), "catalog" },
        [&api](const QJsonObject& p, UserInteraction& i) { return browse(api, "resource.resolve-dependency", p, i); });
    project.insert("instance", string("Installed instance ID."));
    project.insert("world", string("Optional world folder for datapacks."));
    project.insert("replace", boolean());
    api.registerOperation({ "resource.install-version", "Install one selected provider version using the existing indexed resource download task. Dependencies are selected separately.",
        schema(project, { "provider", "kind", "projectId", "versionId", "instance" }), "catalog", true },
        [&api](const QJsonObject& p, UserInteraction& i) { return browse(api, "resource.install-version", p, i); });
    auto recursiveProject = project;
    recursiveProject.insert("maxDepth", QJsonObject{ { "type", "integer" }, { "minimum", 0 }, { "maximum", 32 } });
    recursiveProject.insert("maxItems", QJsonObject{ { "type", "integer" }, { "minimum", 1 }, { "maximum", 256 } });
    recursiveProject.insert("includeOptional", boolean());
    api.registerOperation({ "resource.install-with-dependencies", "Install a selected resource and recursively install required dependencies through the same provider APIs.",
        schema(recursiveProject, { "provider", "kind", "projectId", "versionId", "instance" }), "catalog", true },
        [&api](const QJsonObject& root, UserInteraction& interaction) {
            if (root.value("provider").toString() == "lunapost")
                return ApiResult::failure("LunaPost dependency resolution is unavailable.", 2);
            const int maxDepth = qBound(0, root.value("maxDepth").toInt(8), 32);
            const int maxItems = qBound(1, root.value("maxItems").toInt(64), 256);
            const bool includeOptional = root.value("includeOptional").toBool(false);
            QSet<QString> visited;
            QJsonArray results;
            auto operationParameters = [](const QJsonObject& source) {
                QJsonObject value;
                for (const auto& key : { "provider", "kind", "projectId", "versionId", "instance", "world", "minecraftVersion", "loaders", "pluginLoaders", "replace", "includeChangelog" })
                    if (source.contains(key)) value.insert(key, source.value(key));
                return value;
            };
            std::function<bool(QJsonObject, int)> install = [&](QJsonObject parameters, int depth) {
                if (depth > maxDepth || results.size() >= maxItems) return false;
                const auto key = parameters.value("provider").toString() + ':' + parameters.value("projectId").toString();
                if (visited.contains(key)) return true;
                visited.insert(key);
                const auto response = api.execute("resource.install-version", operationParameters(parameters), interaction);
                const auto data = response.value("data").toObject();
                results.append(QJsonObject{ { "projectId", parameters.value("projectId") }, { "provider", parameters.value("provider") },
                                            { "depth", depth }, { "ok", response.value("ok") }, { "data", data },
                                            { "error", response.value("error") } });
                if (!response.value("ok").toBool()) return false;
                for (const auto& dependencyValue : data.value("dependencies").toArray()) {
                    const auto dependency = dependencyValue.toObject();
                    const auto type = dependency.value("type").toString().toLower();
                    if (type != "required" && !(includeOptional && type == "optional")) continue;
                    if (results.size() >= maxItems) return false;
                    QJsonObject child = operationParameters(root);
                    child.insert("projectId", dependency.value("projectId"));
                    child.insert("versionId", dependency.value("versionId"));
                    if (child.value("versionId").toString().isEmpty()) {
                        const auto resolved = api.execute("resource.resolve-dependency", child, interaction);
                        if (!resolved.value("ok").toBool()) {
                            results.append(QJsonObject{ { "projectId", child.value("projectId") }, { "depth", depth + 1 },
                                { "ok", false }, { "error", resolved.value("error") } });
                            return false;
                        }
                        child.insert("versionId", resolved.value("data").toObject().value("versionId"));
                    }
                    if (!install(child, depth + 1)) return false;
                }
                return true;
            };
            const bool complete = install(root, 0) && !api.isCancellationRequested();
            return ApiResult::success(QJsonObject{ { "complete", complete }, { "cancelled", api.isCancellationRequested() },
                { "items", results }, { "maxDepth", maxDepth }, { "maxItems", maxItems }, { "includeOptional", includeOptional } });
        });
    api.registerOperation({ "component.catalog", "List Minecraft metadata component identifiers.", schema({ { "offline", boolean() }, { "forceReload", boolean() } }), "components" },
        [&api](const QJsonObject& p, UserInteraction& i) { return metadata(api, p, i, true); });
    api.registerOperation({ "component.versions", "List Minecraft or loader versions and requirements for version selection.",
        schema({ { "uid", string("Component UID, such as net.minecraft or net.fabricmc.fabric-loader.") }, { "minecraftVersion", string("Optional Minecraft version filter.") },
            { "offline", boolean() }, { "forceReload", boolean() } }, { "uid" }), "components" },
        [&api](const QJsonObject& p, UserInteraction& i) { return metadata(api, p, i, false); });
}
