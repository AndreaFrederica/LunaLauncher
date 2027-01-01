// SPDX-License-Identifier: MPL-2.0
#include "minecraft/auth/LocalIdentity.h"
#include <QMessageBox>
#include "LauncherApiIntegrations.h"

#include "api/LauncherApiSupport.h"
#include "api/ApiTypes.h"
#include "minecraft/online/Terracotta.h"
#include "minecraft/online/TerracottaDownload.h"
#include "minecraft/online/YukariConnect.h"
#include "minecraft/online/YukariConnectDownload.h"
#include "net/Aria2Manager.h"
#include "net/LunaDownloadLibrary.h"
#include "net/TransferDiagnostics.h"
#include "settings/SettingsObject.h"
#include "BuildConfig.h"
#include "Application.h"
#include "InstanceList.h"
#include "minecraft/auth/AuthlibInjector.h"
#include "minecraft/auth/AuthlibInjectorDownload.h"
#include "minecraft/auth/Nide8Auth.h"
#include "minecraft/auth/Nide8AuthDownload.h"
#include "minecraft/auth/LocalYggdrasil.h"
#include "tools/BaseProfiler.h"
#include "tools/MCEditTool.h"
#include "modplatform/flame/CurseForgeDownloadPageService.h"

#include <QJsonDocument>
#include <QUrl>

namespace {
using namespace ApiSupport;

template <typename Service>
QJsonObject localStatus(const QString& name, Service& service)
{
    return { { "id", name }, { "installed", service.checkCache() }, { "running", service.isProcessRunning() },
             { "version", service.getVersion() }, { "path", service.getLocalPath() } };
}

QJsonObject ariaStatus()
{
    const auto service = Net::Aria2Manager::instance();
    QString reason;
    const auto canInstall = service->canInstallManagedExecutable(&reason);
    return { { "id", "aria2" }, { "installed", !service->findExecutable().isEmpty() }, { "running", service->isRunning() },
             { "enabled", service->isEnabledBySettings() }, { "fallbackToQt", service->fallbackToQtEnabled() },
             { "path", service->findExecutable() }, { "managedPath", service->managedExecutablePath() },
             { "status", service->statusText() }, { "canInstall", canInstall }, { "installUnavailableReason", reason },
             { "maxConcurrentDownloads", service->maxConcurrentDownloads() } };
}

template <typename Service>
QJsonObject roomOperation(Service& service, const QString& action, const QJsonObject& p)
{
    if (action == "start") {
        if (!service.startProcess()) return ApiResult::failure("The integration could not be started.");
        return ApiResult::success(QJsonObject{ { "running", service.isProcessRunning() } });
    }
    if (action == "stop") {
        if (!service.shutdownAndWait()) return ApiResult::failure("The integration did not stop within its shutdown timeout.");
        return ApiResult::success(QJsonObject{ { "running", service.isProcessRunning() } });
    }
    if (!service.isProcessRunning()) return ApiResult::failure("Start the integration process first.", 2);
    if (action == "state") {
        const auto state = service.fetchState();
        if (!state) return ApiResult::failure("The integration did not return a room state.");
        const QStringList states{ "waiting", "host-scanning", "host-starting", "host-ok", "guest-connecting", "guest-starting", "guest-ok", "exception" };
        const auto code = static_cast<int>(state->state);
        QJsonArray profiles;
        for (const auto& profile : state->profiles) profiles.append(profile.toJson());
        QJsonObject data{ { "state", states.value(code, "unknown") }, { "index", state->index }, { "room", state->room },
            { "url", state->url }, { "profileIndex", state->profile_index }, { "profiles", profiles } };
        if (code == 5) data.insert("difficulty", static_cast<int>(state->difficulty));
        if (code == 7) data.insert("exceptionType", static_cast<int>(state->exception_type));
        return ApiResult::success(data);
    }
    if (action == "log") {
        const auto maxBytes = qBound<qint64>(qint64(1), p.value("maxBytes").toInteger(256 * 1024), qint64(1024 * 1024));
        const auto content = service.fetchLog();
        return ApiResult::success(QJsonObject{ { "content", QString::fromUtf8(content.right(maxBytes)) },
            { "truncated", content.size() > maxBytes } });
    }
    bool ok = false;
    if (action == "leave") {
        ok = service.cancelState();
    } else {
        const auto player = p.value("player").toString().trimmed();
        if (player.isEmpty() || player.size() > 128) return ApiResult::failure("player must contain 1 to 128 characters.", 2);
        if (action == "host") {
            ok = service.startScanning(player);
        } else {
            const auto room = p.value("room").toString().trimmed();
            if (room.isEmpty() || room.size() > 4096) return ApiResult::failure("Invalid room code.", 2);
            ok = service.joinRoom(room, player);
        }
    }
    return ok ? ApiResult::success(QJsonObject{ { "accepted", true } }) : ApiResult::failure("The room operation failed.");
}

QJsonObject control(LauncherApi& api, const QString& action, const QJsonObject& p, UserInteraction& interaction)
{
    const auto id = p.value("integration").toString();
    if (id != "aria2" && id != "terracotta" && id != "yukari")
        return ApiResult::failure("integration must be aria2, terracotta, or yukari.", 2);
    if (action == "install") {
        Task::Ptr task;
        if (id == "aria2") {
            QString reason;
            if (!Net::Aria2Manager::instance()->canInstallManagedExecutable(&reason)) return ApiResult::failure(reason, 2);
            task = Net::Aria2Manager::instance()->createInstallTask();
        } else if (id == "terracotta") {
            if (Terracotta::instance().isProcessRunning()) return ApiResult::failure("Stop Terracotta before updating it.", 2);
            task = makeShared<TerracottaDownload>(p.value("mirror").toBool());
        } else {
            if (YukariConnect::instance().isProcessRunning()) return ApiResult::failure("Stop Yukari before updating it.", 2);
            task = makeShared<YukariConnectDownload>(p.value("mirror").toBool());
        }
        QString error;
        if (!wait(api, task, interaction, error)) return ApiResult::failure(error);
        return ApiResult::success(QJsonObject{ { "integration", id }, { "installed", true } });
    }
    if (id == "aria2") {
        auto service = Net::Aria2Manager::instance();
        QString error;
        if (action == "start") {
            if (!service->ensureStarted(&error)) return ApiResult::failure(error);
        } else if (action == "stop") {
            service->shutdown();
        } else {
            return ApiResult::failure("This room operation is not supported by Aria2.", 2);
        }
        return ApiResult::success(ariaStatus());
    }
    if (id == "terracotta") return roomOperation(Terracotta::instance(), action, p);
    return roomOperation(YukariConnect::instance(), action, p);
}
}  // namespace

void registerLauncherApiIntegrationOperations(LauncherApi& api)
{
    api.registerOperation({ "external-tool.check", "Check a configured profiler, MCEdit, or CurseForge download tool using its existing validator.",
        schema({ { "tool", string("jprofiler, jvisualvm, mcedit, or curseforge.") }, { "path", string("Installation path to validate.") } }, { "tool", "path" }), "integrations" },
        [](const QJsonObject& p, UserInteraction&) {
            const auto tool = p.value("tool").toString(), path = p.value("path").toString();
            QString error; bool valid = false, headless = false;
            if (tool == "mcedit") valid = APPLICATION->mcedit()->check(path, error);
            else if (tool == "curseforge") valid = CurseForgeDownloadPageService::probeExternalTool(path, &error, &headless);
            else {
                const auto factory = APPLICATION->profilers().value(tool);
                if (!factory) return ApiResult::failure("Unknown external tool.", 2);
                valid = factory->check(path, &error);
            }
            return ApiResult::success(QJsonObject{ { "valid", valid }, { "error", error }, { "supportsHeadless", headless } });
        });
    for (const QString action : { "status", "install", "remove" }) {
        api.registerOperation({ "authentication.helper." + action, "Manage the authlib-injector or nide8auth helper: " + action + ".",
            schema({ { "helper", string("authlib-injector or nide8auth.") }, { "confirm", boolean() } }, { "helper" }), "integrations", action != "status" },
            [&api, action](const QJsonObject& p, UserInteraction& interaction) {
                const auto helper = p.value("helper").toString();
                const bool authlib = helper == "authlib-injector";
                if (!authlib && helper != "nide8auth") return ApiResult::failure("Unknown authentication helper.", 2);
                const auto path = authlib ? AuthlibInjector::instance().getLocalPath() : Nide8Auth::instance().getLocalPath();
                if (action == "install") {
                    Task::Ptr task;
                    if (authlib) task = makeShared<AuthlibInjectorDownload>(); else task = makeShared<Nide8AuthDownload>();
                    QString error;
                    if (!wait(api, task, interaction, error)) return ApiResult::failure(error);
                } else if (action == "remove") {
                    if (!p.value("confirm").toBool()) return ApiResult::failure("Removal requires confirm=true.", 2);
                    for (int row = 0; row < APPLICATION->instances()->count(); ++row)
                        if (APPLICATION->instances()->at(row)->isRunning()) return ApiResult::failure("Stop running instances before removing authentication helpers.", 2);
                    if (QFileInfo::exists(path) && !QFile::remove(path)) return ApiResult::failure("Could not remove authentication helper.");
                    if (authlib) {
                        const auto metadata = AuthlibInjector::instance().getMetadataPath();
                        if (QFileInfo::exists(metadata) && !QFile::remove(metadata)) return ApiResult::failure("Helper removed, but metadata removal failed.");
                    }
                }
                const QFileInfo file(path);
                return ApiResult::success(QJsonObject{ { "helper", helper }, { "path", path }, { "installed", file.isFile() },
                    { "size", file.size() }, { "valid", authlib ? AuthlibInjector::instance().checkCache() : Nide8Auth::instance().checkCache() },
                    { "version", authlib && file.isFile() ? AuthlibInjector::instance().getVersion() : QString() } });
            });
    }
    api.registerOperation({ "yggdrasil.cache.status", "Read the embedded Yggdrasil metadata, texture and account cache state.",
                            schema({}), "cache" },
                           [](const QJsonObject&, UserInteraction&) {
                               QJsonObject status;
                               QString error;
                               if (!LocalYggdrasil::instance().cacheStatus(status, error)) return ApiResult::failure(error);
                               return ApiResult::success(status);
                           });
    api.registerOperation({ "yggdrasil.cache.entries", "List cached resource metadata without credentials or response bodies.",
                            schema({ { "cursor", string("Optional page cursor.") } }), "cache" },
                           [](const QJsonObject& p, UserInteraction&) {
                               QJsonObject result;
                               QString error;
                               const auto cursor = QString::fromLatin1(QUrl::toPercentEncoding(p.value("cursor").toString()));
                               if (!LocalYggdrasil::instance().request("GET", "cache/entries?limit=100&cursor=" + cursor, {}, result, error))
                                   return ApiResult::failure(error);
                               return ApiResult::success(result);
                           });
    api.registerOperation({ "yggdrasil.cache.purge", "Remove entries from the embedded Yggdrasil cache.",
                            schema({ { "routeId", string("Optional cache route id.") }, { "key", string("Optional exact cache key.") },
                                     { "confirm", boolean() } }, { "confirm" }), "cache", true },
                           [](const QJsonObject& p, UserInteraction&) {
                               if (!p.value("confirm").toBool()) return ApiResult::failure("Cache purging requires confirm=true.", 2);
                               QJsonObject result;
                               QString error;
                               if (!LocalYggdrasil::instance().purgeCache(p.value("routeId").toString(), p.value("key").toString(), result, error))
                                   return ApiResult::failure(error);
                               return ApiResult::success(result);
                           });
    // The authlib-injector metadata endpoint is useful to account UIs before a
    // user creates a Yggdrasil account. Keep it separate from installation so
    // frontends can validate a skin server without downloading a Java agent.
    api.registerOperation({ "authentication.yggdrasil.metadata", "Fetch and parse Yggdrasil server metadata.",
                            schema({ { "url", string("Yggdrasil metadata URL.") }, { "includeRaw", boolean() } }, { "url" }), "accounts" },
                           [](const QJsonObject& p, UserInteraction&) {
                               const QUrl url(p.value("url").toString(), QUrl::TolerantMode);
                               if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https"))
                                   return ApiResult::failure("url must be an HTTP(S) URL.", 2);
                               const auto encoded = AuthlibInjector::instance().getYggdrasilMeta(url.toString());
                               if (encoded.isEmpty()) return ApiResult::failure("The Yggdrasil metadata request failed.");
                               const auto bytes = QByteArray::fromBase64(encoded.toUtf8());
                               QJsonParseError parseError;
                               const auto document = QJsonDocument::fromJson(bytes, &parseError);
                               if (parseError.error != QJsonParseError::NoError || !document.isObject())
                                   return ApiResult::failure("The Yggdrasil server returned invalid metadata JSON.");
                               QJsonObject result{ { "url", url.toString() }, { "metadata", document.object() } };
                               if (p.value("includeRaw").toBool()) result.insert("raw", encoded);
                               return ApiResult::success(result);
                           });
    using namespace ApiSupport;
    api.registerOperation({ "integration.status", "Read installation and process state for optional integrations.", schema({}), "integrations" },
        [](const QJsonObject&, UserInteraction&) { return ApiResult::success(QJsonArray{
            ariaStatus(), localStatus("terracotta", Terracotta::instance()), localStatus("yukari", YukariConnect::instance()) }); });
    const auto integration = string("aria2, terracotta, or yukari; room operations require terracotta or yukari.");
    for (const auto& action : { QString("install"), QString("start"), QString("stop"), QString("state"), QString("log"),
                               QString("host"), QString("join"), QString("leave") }) {
        QJsonObject properties{ { "integration", integration } };
        QJsonArray required{ "integration" };
        if (action == "install") properties.insert("mirror", boolean());
        if (action == "log") properties.insert("maxBytes", QJsonObject{ { "type", "integer" }, { "minimum", 1 }, { "maximum", 1048576 } });
        if (action == "host" || action == "join") { properties.insert("player", string("Player display name.")); required.append("player"); }
        if (action == "join") { properties.insert("room", string("Room code.")); required.append("room"); }
        api.registerOperation({ "integration." + action, "Optional integration operation: " + action + ".",
            schema(properties, required), "integrations", action != "state" && action != "log" },
            [&api, action](const QJsonObject& p, UserInteraction& i) { return control(api, action, p, i); });
    }
    api.registerOperation({ "download.diagnostics", "Read process-local transfer routes and native activity without starting a downloader.", schema({}), "integrations" },
        [](const QJsonObject&, UserInteraction&) {
            auto& lib = LunaDownloadLibrary::instance();
            const auto settings = APPLICATION->settings();
            return ApiResult::success(QJsonObject{
                { "configuredBackend", settings->get("DownloadBackend").toInt() },
                { "nativeEnabled", BuildConfig.LUNA_DOWNLOAD_ENABLED },
                { "nativeLoaded", lib.isLoaded() },
                { "nativeHttp", lib.supportsHttp() },
                { "nativeLoadFailed", !lib.isLoaded() && !lib.errorString().isEmpty() },
                { "activeChunks", lib.globalActiveThreads() },
                { "fileLimit", qBound(1, settings->get("LunaDownloadThreadLimit").toInt(), 64) },
                { "chunkLimit", qBound(1, settings->get("LunaDownloadChunkLimit").toInt(), 16) },
                { "routes", Net::TransferDiagnostics::instance().snapshot() }
            });
        });
    api.registerOperation({ "aria2.downloads", "Read the Aria2 download queue.", schema({}), "integrations" },
        [](const QJsonObject&, UserInteraction&) {
            QJsonArray entries;
            for (const auto& d : Net::Aria2Manager::instance()->downloads()) entries.append(QJsonObject{
                { "gid", d.gid }, { "url", d.url }, { "path", d.path }, { "status", d.status }, { "errorCode", d.errorCode },
                { "errorMessage", d.errorMessage }, { "completedLength", d.completedLength }, { "totalLength", d.totalLength }, { "downloadSpeed", d.downloadSpeed } });
            return ApiResult::success(entries);
        });
    api.registerOperation({ "aria2.cancel", "Request cancellation of one Aria2 download.", schema({ { "gid", string("Download GID.") } }, { "gid" }), "integrations", true },
        [](const QJsonObject& p, UserInteraction&) {
            const auto gid = p.value("gid").toString();
            auto service = Net::Aria2Manager::instance();
            for (const auto& d : service->downloads()) {
                if (d.gid != gid) continue;
                service->removeDownload(gid);
                return ApiResult::success(QJsonObject{ { "gid", gid }, { "requested", true } });
            }
            return ApiResult::failure("Download GID not found.", 2);
        });
    api.registerOperation({ "aria2.clear-finished", "Clear finished Aria2 download records.", schema({}), "integrations", true },
        [](const QJsonObject&, UserInteraction&) { Net::Aria2Manager::instance()->clearFinished(); return ApiResult::success(); });
    api.registerOperation({ "aria2.remove", "Remove the managed Aria2 executable.", schema({ { "confirm", boolean() } }, { "confirm" }), "integrations", true },
        [](const QJsonObject& p, UserInteraction&) {
            if (!p.value("confirm").toBool()) return ApiResult::failure("Removal requires confirm=true.", 2);
            QString error;
            if (!Net::Aria2Manager::instance()->removeManagedExecutable(&error)) return ApiResult::failure(error);
            return ApiResult::success();
        });
    api.registerOperation({ "integration.retry", "Retry a failed Yukari room connection.", schema({ { "integration", integration } }, { "integration" }), "integrations" },
        [](const QJsonObject& p, UserInteraction&) {
            if (p.value("integration").toString() != "yukari") return ApiResult::failure("Retry is only available for Yukari.", 2);
            if (!YukariConnect::instance().isProcessRunning() || !YukariConnect::instance().retryRoom()) return ApiResult::failure("Yukari room retry failed.");
            return ApiResult::success(QJsonObject{ { "accepted", true } });
        });
    api.registerOperation({ "local.yggdrasil.status", "Read the managed local Yggdrasil service configuration and user database.",
        schema({}), "integrations" },
        [](const QJsonObject&, UserInteraction&) {
            auto& service = LocalYggdrasil::instance();
            QString error;
            const bool running = service.ensureRunning(error);
            QJsonArray users;
            if (running && !service.listUsers(users, error) && error.isEmpty())
                error = QObject::tr("Could not read the local user list.");
            const auto settings = APPLICATION->settings();
            return ApiResult::success(QJsonObject{
                { "running", running }, { "url", service.apiUrl() }, { "dataDirectory", service.dataDirectory() },
                { "external", settings->get("LocalYggdrasilExternal").toBool() },
                { "port", settings->get("LocalYggdrasilPort").toInt() },
                { "publicUrl", settings->get("LocalYggdrasilPublicUrl").toString() },
                { "users", users }, { "error", error },
            });
        });
    api.registerOperation({ "local.yggdrasil.configure", "Apply the local Yggdrasil listen mode and restart the managed service.",
        schema({ { "external", boolean() },
                 { "port", QJsonObject{ { "type", "integer" }, { "minimum", 1 }, { "maximum", 65535 } } },
                 { "publicUrl", string("Public HTTP URL used by clients when external access is enabled.") } }), "integrations", true },
        [](const QJsonObject& p, UserInteraction&) {
            const bool external = p.value("external").toBool();
            const int port = p.value("port").toInt(25585);
            const auto publicUrl = p.value("publicUrl").toString().trimmed();
            if (port < 1 || port > 65535) return ApiResult::failure("Port must be between 1 and 65535.", 2);
            if (external) {
                const QUrl url(publicUrl, QUrl::TolerantMode);
                if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https"))
                    return ApiResult::failure("An HTTP(S) public URL is required for external access.", 2);
            }
            auto settings = APPLICATION->settings();
            settings->set("LocalYggdrasilExternal", external);
            settings->set("LocalYggdrasilPort", port);
            settings->set("LocalYggdrasilPublicUrl", publicUrl);
            QString error;
            if (!LocalYggdrasil::instance().restart(error)) return ApiResult::failure(error);
            return ApiResult::success(QJsonObject{ { "running", true }, { "url", LocalYggdrasil::instance().apiUrl() },
                { "external", external }, { "port", port }, { "publicUrl", publicUrl } });
        });
    api.registerOperation({ "local.yggdrasil.device.manage", "Open the local trusted-device dialog.",
        schema({ { "id", string("User id.") } }, { "id" }), "integrations", true },
        [](const QJsonObject& p, UserInteraction&) {
            QString error;
            const auto id = p.value("id").toString();
            if (id.isEmpty()) return ApiResult::failure("Missing local user.");
            const auto updated = LocalIdentity::manage(nullptr, id, error);
            if (!error.isEmpty()) return ApiResult::failure(error);
            return ApiResult::success(QJsonObject{{"updated",updated}});
        });
    api.registerOperation({ "local.yggdrasil.users.list", "List users in the managed local Yggdrasil database.", schema({}), "integrations" },
        [](const QJsonObject&, UserInteraction&) {
            QJsonArray users;
            QString error;
            if (!LocalYggdrasil::instance().listUsers(users, error)) return ApiResult::failure(error);
            return ApiResult::success(QJsonObject{ { "users", users } });
        });
    api.registerOperation({ "local.yggdrasil.users.create", "Create a local Yggdrasil user.",
        schema({ { "username", string("User name.") }, { "password", string("Password.") } }, { "username", "password" }), "integrations", true },
        [](const QJsonObject& p, UserInteraction&) {
            QJsonObject user;
            QString error;
            if (!LocalYggdrasil::instance().createUser(p.value("username").toString(), p.value("password").toString(), user, error))
                return ApiResult::failure(error);
            return ApiResult::success(user);
        });
    api.registerOperation({ "local.yggdrasil.users.remove", "Remove a local Yggdrasil user.",
        schema({ { "id", string("User id.") }, { "confirm", boolean() } }, { "id", "confirm" }), "integrations", true },
        [](const QJsonObject& p, UserInteraction&) {
            if (!p.value("confirm").toBool()) return ApiResult::failure("Removal requires confirm=true.", 2);
            QString error;
            if (!LocalYggdrasil::instance().removeUser(p.value("id").toString(), error)) return ApiResult::failure(error);
            return ApiResult::success(QJsonObject{ { "removed", true } });
        });
}
