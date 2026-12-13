// SPDX-License-Identifier: GPL-3.0-only
#include "LocalYggdrasil.h"
#include "MinecraftUuid.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QNetworkProxyQuery>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScopedValueRollback>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include "AccountData.h"
#include "Application.h"
#include "AuthlibInjector.h"
#include "AuthlibInjectorDownloadTask.h"
#include "BuildConfig.h"
#include "settings/SettingsObject.h"
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
QString normalizedProfileId(const QString& value)
{
    const auto parsed = parseMinecraftUuid(value.trimmed());
    if (parsed.isNull())
        return value.trimmed().toLower();
    return parsed.toString(QUuid::WithoutBraces).remove('-').toLower();
}
}

LocalYggdrasil& LocalYggdrasil::instance()
{
    static auto* service = new LocalYggdrasil(QCoreApplication::instance());
    return *service;
}

LocalYggdrasil::LocalYggdrasil(QObject* parent) : QObject(parent)
{
    m_cacheNetwork = makeShared<QNetworkAccessManager>();
    m_cacheNetwork->setProxy(QNetworkProxy::NoProxy);
#ifdef Q_OS_WIN
    m_process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
#endif
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &LocalYggdrasil::stop);
    // Do not log stdout: the single ready message contains the management token.
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] { m_process.readAllStandardError(); });
}

void LocalYggdrasil::stop()
{
    m_process.closeWriteChannel();
    if (!m_process.waitForFinished(3000)) {
        m_process.kill();
        m_process.waitForFinished(1000);
    }
    m_managementToken.clear();
    m_url.clear();
    m_cacheConfiguration.clear();
}

bool LocalYggdrasil::ensureRunning(QString& error)
{
    if (m_process.state() == QProcess::Running && !m_url.isEmpty())
        return true;
    if (m_starting) {
        error = tr("The enhanced offline service is starting. Please try again.");
        return false;
    }
    QScopedValueRollback<bool> starting(m_starting, true);
    m_url.clear();
    m_managementToken.clear();
    m_cacheConfiguration.clear();
    auto executable = QDir(QCoreApplication::applicationDirPath())
                          .filePath(
                              "yggdrasil-server"
#ifdef Q_OS_WIN
                              ".exe"
#endif
                          );
    if (!QFileInfo::exists(executable)) {
        error = tr("Enhanced offline service is not installed. Install yggdrasil-server beside the launcher.");
        return false;
    }
    m_process.setProgram(executable);
    const auto settings = APPLICATION->settings();
    const bool external = settings->get("LocalYggdrasilExternal").toBool();
    int port = settings->get("LocalYggdrasilPort").toInt();
    if (port <= 0 || port > 65535) port = 25585;
    const auto publicUrl = settings->get("LocalYggdrasilPublicUrl").toString().trimmed();
    QStringList arguments{ "--launcher", "--listen", external ? QString("0.0.0.0:%1").arg(port) : QString("127.0.0.1:0"),
                           "--data-dir", QDir(APPLICATION->dataRoot()).absoluteFilePath("yggdrasil") };
    if (external && !publicUrl.isEmpty()) arguments << "--public-url" << publicUrl;
    m_process.setArguments(arguments);
    m_process.start();
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    auto ready = connect(&m_process, &QProcess::readyReadStandardOutput, &loop, [&] {
        if (m_process.canReadLine())
            loop.quit();
    });
    auto failed = connect(&m_process, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
    auto exited = connect(&m_process, &QProcess::finished, &loop, &QEventLoop::quit);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    if (!m_process.canReadLine())
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    disconnect(ready);
    disconnect(failed);
    disconnect(exited);
    QJsonParseError parseError;
    const auto responseDocument = QJsonDocument::fromJson(m_process.readLine(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !responseDocument.isObject()) {
        error = tr("Could not start the enhanced offline service. Its startup response was invalid.");
        stop();
        return false;
    }
    const auto response = responseDocument.object();
    const QUrl url(response.value("url").toString());
    const auto token = response.value("managementToken").toString().toLatin1();
    if (!response.value("ready").toBool() || url.scheme() != "http" || url.host() != "127.0.0.1" || url.port() <= 0 ||
        token.size() != 64) {
        error = tr("Could not start the enhanced offline service. Check its data directory and installation.");
        stop();
        return false;
    }
    m_url = url.toString();
    m_managementToken = token;
    return true;
}

bool LocalYggdrasil::request(const QByteArray& method,
                             const QString& path,
                             const QByteArray& body,
                             QJsonObject& result,
                             QString& error,
                             const QByteArray& contentType)
{
    if (!ensureRunning(error))
        return false;
    error.clear();
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(QUrl(m_url + "/api/v1/" + path));
    request.setRawHeader("Authorization", "Bearer " + m_managementToken);
    request.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(path == "cache/purge" ? 60000 : 15000);
    auto* reply = network.sendCustomRequest(request, method, body);
    QEventLoop loop;
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    QJsonParseError parseError;
    const auto response = QJsonDocument::fromJson(reply->readAll(), &parseError);
    result = response.object();
    const bool success = reply->error() == QNetworkReply::NoError;
    if (!success) {
        error = result.value("error").toObject().value("message").toString();
        if (error.isEmpty())
            error = reply->errorString();
        if (error.isEmpty() && parseError.error != QJsonParseError::NoError)
            error = parseError.errorString();
    } else {
        error.clear();
    }
    return success;
}

bool LocalYggdrasil::cacheStatus(QJsonObject& status, QString& error)
{
    if (!ensureRunning(error))
        return false;

    // Configure the launcher routes when the normal metadata cache setting is
    // enabled. This also refreshes the paths after a service restart.
    const bool configured = configureCache();
    QJsonObject stats;
    if (!request("GET", "cache/stats", {}, stats, error))
        return false;
    QJsonObject routes;
    if (!request("GET", "cache/routes?limit=200", {}, routes, error))
        return false;
    status = { { "running", true },
               { "enabled", APPLICATION->settings()->get("LocalServiceCache").toBool() },
               { "accountCacheEnabled", APPLICATION->settings()->get("YggdrasilAccountCache").toBool() },
               { "configured", configured },
               { "dataDirectory", dataDirectory() },
               { "metadataPath", m_metadataPath },
               { "texturesPath", m_texturesPath },
               { "stats", stats },
               { "routes", routes.value("items").toArray() },
               { "routeCount", routes.value("total").toInt(routes.value("items").toArray().size()) } };
    return true;
}

bool LocalYggdrasil::purgeCache(const QString& routeId, const QString& key, QJsonObject& result, QString& error)
{
    QJsonObject body;
    if (!routeId.trimmed().isEmpty()) body.insert("route_id", routeId.trimmed());
    if (!key.trimmed().isEmpty()) body.insert("key", key.trimmed());
    return request("POST", "cache/purge", QJsonDocument(body).toJson(QJsonDocument::Compact), result, error);
}

bool LocalYggdrasil::restart(QString& error)
{
    stop();
    return ensureRunning(error);
}

QString LocalYggdrasil::dataDirectory() const
{
    return QDir(APPLICATION->dataRoot()).absoluteFilePath("yggdrasil");
}

bool LocalYggdrasil::listUsers(QJsonArray& users, QString& error)
{
    QJsonObject response;
    if (!request("GET", "users?limit=200", {}, response, error)) return false;
    users = response.value("items").toArray();
    return true;
}

bool LocalYggdrasil::createUser(const QString& username, const QString& password, QJsonObject& user, QString& error)
{
    if (username.trimmed().isEmpty() || password.isEmpty()) {
        error = tr("A username and password are required.");
        return false;
    }
    return request("POST", "users", QJsonDocument(QJsonObject{ { "username", username.trimmed() }, { "password", password } }).toJson(),
                   user, error);
}

bool LocalYggdrasil::removeUser(const QString& id, QString& error)
{
    if (id.isEmpty()) {
        error = tr("A user id is required.");
        return false;
    }
    QJsonObject ignored;
    return request("DELETE", "users/" + QUrl::toPercentEncoding(id), {}, ignored, error);
}

bool LocalYggdrasil::uploadSkin(const QString& profileId, const QString& path, const QString& variant, QString& error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = tr("Could not read the skin PNG.");
        return false;
    }
    const auto body = file.readAll();
    if (body.isEmpty() || body.size() > 2 * 1024 * 1024) {
        error = tr("The skin PNG is empty or too large.");
        return false;
    }
    const auto model = variant == "slim" ? "slim" : "classic";
    QJsonObject ignored;
    return request("PUT", "profiles/" + QString::fromLatin1(QUrl::toPercentEncoding(profileId)) + "/skin?model=" + model,
                   body, ignored, error, "image/png");
}

bool LocalYggdrasil::deleteSkin(const QString& profileId, QString& error)
{
    QJsonObject ignored;
    return request("DELETE", "profiles/" + QString::fromLatin1(QUrl::toPercentEncoding(profileId)) + "/skin", {}, ignored, error);
}

bool LocalYggdrasil::profileInfo(const QString& profileId, QJsonObject& profile, QString& error)
{
    if (profileId.trimmed().isEmpty()) {
        error = tr("The local account has no selected profile.");
        return false;
    }
    return request("GET", "profiles/" + QString::fromLatin1(QUrl::toPercentEncoding(profileId.trimmed())), {}, profile, error);
}

bool LocalYggdrasil::resolveProfileId(const QString& profileId,
                                      const QString& profileName,
                                      QString& resolvedId,
                                      QString& error)
{
    QJsonObject profiles;
    if (!request("GET", "profiles?limit=200", {}, profiles, error))
        return false;

    const auto wantedId = normalizedProfileId(profileId);
    const auto wantedName = profileName.trimmed();
    QString idMatch;
    for (const auto& value : profiles.value("items").toArray()) {
        const auto candidate = value.toObject();
        const auto candidateId = candidate.value("id").toString().trimmed();
        if (candidateId.isEmpty())
            continue;
        // A name match is preferred when repairing an account whose old UUID
        // belongs to a previous local database. Fall back to the UUID when a
        // profile was legitimately renamed.
        if (!wantedName.isEmpty() && candidate.value("name").toString().compare(wantedName, Qt::CaseInsensitive) == 0) {
            resolvedId = candidateId;
            return true;
        }
        if (!profileId.trimmed().isEmpty() && normalizedProfileId(candidateId) == wantedId)
            idMatch = candidateId;
    }
    if (!idMatch.isEmpty()) {
        resolvedId = idMatch;
        return true;
    }

    if (wantedName.isEmpty()) {
        error = tr("The local profile is no longer present. Re-authenticate this LocalServer account to recreate it.");
    } else {
        error = tr("The LocalServer profile '%1' is no longer present. Re-authenticate this account to recreate it.").arg(wantedName);
    }
    return false;
}

bool LocalYggdrasil::createProfile(const QString& name, const QString& password, const QString& uuid, QJsonObject& profile, QString& error)
{
    QJsonObject user;
    if (!request("POST", "users", QJsonDocument(QJsonObject{ { "username", name }, { "password", password } }).toJson(), user, error))
        return false;
    QJsonObject scheme{ { "kind", "offline_player" } };
    if (!uuid.isEmpty())
        scheme = { { "kind", "fixed" }, { "uuid", parseMinecraftUuid(uuid).toString(QUuid::WithoutBraces) } };
    const QJsonObject data{ { "user_id", user.value("id") }, { "name", name }, { "uuid_scheme", scheme } };
    if (request("POST", "profiles", QJsonDocument(data).toJson(), profile, error))
        return true;
    // Undo the new empty user when profile creation fails (for example duplicate UUID).
    QJsonObject ignored;
    QString ignoredError;
    request("DELETE", "users/" + user.value("id").toString(), {}, ignored, ignoredError);
    return false;
}

bool LocalYggdrasil::ensureProfile(const QString& name, const QString& password, QJsonObject& profile, QString& error)
{
    QJsonObject users;
    if (!request("GET", "users?limit=200", {}, users, error))
        return false;
    QString userId;
    for (const auto& value : users.value("items").toArray()) {
        const auto user = value.toObject();
        if (user.value("username").toString().compare(name, Qt::CaseInsensitive) == 0) {
            userId = user.value("id").toString();
            break;
        }
    }
    QJsonObject profiles;
    if (!request("GET", "profiles?limit=200", {}, profiles, error))
        return false;

    for (const auto& value : profiles.value("items").toArray()) {
        const auto candidate = value.toObject();
        if (candidate.value("user_id").toString() == userId) {
            profile = candidate;
            return true;
        }
    }

    // A launcher-managed account snapshot owns the profile identity, but its
    // synthetic user id is not a usable login name.  Rebind that synthetic
    // user to the credentials entered in the local-login dialog instead of
    // trying to create a second profile with the same Minecraft name.  This
    // preserves the UUID and cached textures while making the local service
    // usable after an account was previously cached or a login was retried.
    QJsonObject sameName;
    for (const auto& value : profiles.value("items").toArray()) {
        const auto candidate = value.toObject();
        if (candidate.value("name").toString().compare(name.trimmed(), Qt::CaseInsensitive) == 0) {
            sameName = candidate;
            break;
        }
    }
    if (!sameName.isEmpty()) {
        const auto ownerId = sameName.value("user_id").toString();
        if (!ownerId.startsWith("snapshot-")) {
            error = tr("A local profile named '%1' is already owned by another user.").arg(name.trimmed());
            return false;
        }

        // A previous failed attempt can leave an empty user with the same
        // username. It has no profile (verified above), so removing it is
        // safe and allows the snapshot user to take over the credentials.
        if (!userId.isEmpty() && userId != ownerId) {
            QJsonObject ignored;
            QString removeError;
            if (!request("DELETE", "users/" + QUrl::toPercentEncoding(userId), {}, ignored, removeError)) {
                error = tr("Could not repair the previous local account: %1").arg(removeError);
                return false;
            }
        }

        QJsonObject ignored;
        QString updateError;
        const auto encodedOwner = QUrl::toPercentEncoding(ownerId);
        if (!request("PATCH", "users/" + encodedOwner,
                     QJsonDocument(QJsonObject{ { "username", name.trimmed() } }).toJson(), ignored, updateError) ||
            !request("POST", "users/" + encodedOwner + "/password",
                     QJsonDocument(QJsonObject{ { "password", password } }).toJson(), ignored, updateError)) {
            error = tr("Could not repair the cached local profile: %1").arg(updateError);
            return false;
        }
        profile = sameName;
        return true;
    }

    if (userId.isEmpty())
        return createProfile(name, password, {}, profile, error);

    QJsonObject created;
    const auto body = QJsonDocument(QJsonObject{ { "user_id", userId },
                                                  { "name", name },
                                                  { "uuid_scheme", QJsonObject{ { "kind", "offline_player" } } } })
                          .toJson();
    if (!request("POST", "profiles", body, created, error))
        return false;
    profile = created;
    return true;
}

namespace {
QJsonObject cacheTransport(const QUrl& destination)
{
    auto proxies = QNetworkProxyFactory::proxyForQuery(QNetworkProxyQuery(destination));
    for (const auto& proxy : proxies) {
        if (proxy.type() == QNetworkProxy::NoProxy)
            break;
        const bool socks = proxy.type() == QNetworkProxy::Socks5Proxy;
        if (!socks && proxy.type() != QNetworkProxy::HttpProxy && proxy.type() != QNetworkProxy::HttpCachingProxy)
            continue;
        QUrl url;
        url.setScheme(socks ? "socks5h" : "http");
        url.setHost(proxy.hostName());
        url.setPort(proxy.port());
        if (!proxy.user().isEmpty())
            url.setUserName(proxy.user());
        if (!proxy.password().isEmpty())
            url.setPassword(proxy.password());
        return { { "kind", socks ? "socks5h" : "http_proxy" }, { "proxy_url", url.toString(QUrl::FullyEncoded) } };
    }
    return { { "kind", "direct" } };
}
}  // namespace

bool LocalYggdrasil::ensureCacheService()
{
    if (!APPLICATION->settings()->get("LocalServiceCache").toBool() || QDateTime::currentMSecsSinceEpoch() < m_cacheRetryAfter)
        return false;
    if (m_starting)
        return false;
    QString error;
    if (!ensureRunning(error)) {
        m_cacheRetryAfter = QDateTime::currentMSecsSinceEpoch() + 60000;
        return false;
    }
    return true;
}

bool LocalYggdrasil::ensureAccountCacheService()
{
    auto* settings = APPLICATION->settings();
    const bool enabled = settings->get("LocalServiceCache").toBool() || settings->get("YggdrasilAccountCache").toBool();
    if (!enabled)
        return false;
    QString error;
    return ensureRunning(error);
}

bool LocalYggdrasil::configureCache()
{
    if (!ensureCacheService())
        return false;
    auto source = APPLICATION->settings()->get("MetaURLOverride").toString();
    if (source.isEmpty())
        source = BuildConfig.META_URL;
    const QUrl root(source);
    // Non-HTTP metadata overrides retain their existing behavior.
    if ((root.scheme() != "https" && root.scheme() != "http") || !root.userInfo().isEmpty() || root.hasQuery() || root.hasFragment())
        return false;
    const auto configuration =
        QJsonDocument(QJsonObject{ { "metadata_url", source },
                                   { "transport", cacheTransport(root) },
                                   { "textures_transport", cacheTransport(QUrl("https://textures.minecraft.net/")) } })
            .toJson(QJsonDocument::Compact);
    QString error;
    if (configuration == m_cacheConfiguration)
        return true;
    QJsonObject result;
    if (!request("PUT", "launcher/cache", configuration, result, error)) {
        qWarning() << "Local resource cache configuration failed:" << error;
        m_cacheRetryAfter = QDateTime::currentMSecsSinceEpoch() + 60000;
        return false;
    }
    m_metadataPath = result.value("metadata_path").toString();
    m_texturesPath = result.value("textures_path").toString();
    if (!m_metadataPath.startsWith("/cache/") || !m_texturesPath.startsWith("/cache/"))
        return false;
    m_cacheConfiguration = configuration;
    return true;
}

QUrl LocalYggdrasil::metadataUrl(const QUrl& source)
{
    if (!configureCache())
        return source;
    auto base = APPLICATION->settings()->get("MetaURLOverride").toString();
    if (base.isEmpty())
        base = BuildConfig.META_URL;
    auto root = QUrl(base).resolved(QUrl("."));
    if (!root.isParentOf(source))
        return source;
    QUrl local(m_url + m_metadataPath);
    local.setPath(local.path() + source.path().mid(root.path().size()));
    local.setQuery(source.query());
    return local;
}

QUrl LocalYggdrasil::textureUrl(const QUrl& source)
{
    if (source.host() != "textures.minecraft.net" || (source.scheme() != "http" && source.scheme() != "https") || source.port() != -1 ||
        !source.userInfo().isEmpty() || source.hasQuery() || source.hasFragment() || !configureCache())
        return source;
    QUrl local(m_url + m_texturesPath);
    local.setPath(local.path() + source.path().mid(1));
    return local;
}

bool LocalYggdrasil::isCacheUrl(const QUrl& url) const
{
    const QUrl root(m_url);
    return !m_url.isEmpty() && url.scheme() == root.scheme() && url.host() == root.host() && url.port() == root.port() &&
           url.path().startsWith("/cache/");
}

void LocalYggdrasil::saveAccountSnapshot(AccountData& data)
{
    const auto snapshot = data.cachedSnapshot();
    if (snapshot.isEmpty() || !ensureAccountCacheService())
        return;
    QJsonObject result;
    QString error;
    if (!request("PUT", "account-snapshots/" + data.profileId(), QJsonDocument(snapshot).toJson(), result, error))
        qWarning() << "Could not save the local account snapshot:" << error;
    else
        data.cacheState = CacheState::Cached;
    if (!AuthlibInjector::instance().checkCache() && !m_agentPreparation) {
        auto* task = new AuthlibInjectorDownloadTask(nullptr);
        task->setParent(this);
        m_agentPreparation = task;
        connect(task, &Task::finished, task, &QObject::deleteLater);
        connect(task, &Task::failed, this,
                [](const QString& reason) { qWarning() << "Local authentication preparation failed:" << reason; });
        task->start();
    }
}

void LocalYggdrasil::restoreAccountSnapshot(AccountData& data)
{
    if ((data.type != AccountType::MSA && data.type != AccountType::Yggdrasil) || data.profileId().isEmpty() || !ensureAccountCacheService())
        return;
    QJsonObject result;
    QString error;
    if (request("GET", "account-snapshots/" + data.profileId(), {}, result, error))
        data.restoreCachedSnapshot(result);
}

void LocalYggdrasil::removeAccountSnapshot(const QString& uuid)
{
    // Deletion also works when caching has since been disabled.
    QString error;
    QJsonObject result;
    if (!uuid.isEmpty() && ensureRunning(error))
        request("DELETE", "account-snapshots/" + uuid, {}, result, error);
}

bool LocalYggdrasil::hasAccountSnapshot(AccountData& data)
{
    data.cacheState = CacheState::NotCached;
    if ((data.type != AccountType::MSA && data.type != AccountType::Yggdrasil) ||
        data.profileId().isEmpty() ||
        (data.type == AccountType::MSA && (!APPLICATION->settings()->get("LocalServiceCache").toBool() ||
                                           !data.officialVerifiedAt.isValid() || !data.minecraftEntitlement.ownsMinecraft)) ||
        (data.type == AccountType::Yggdrasil && !APPLICATION->settings()->get("YggdrasilAccountCache").toBool()) || !ensureAccountCacheService())
        return false;
    QJsonObject snapshot;
    QString error;
    const bool cached = request("GET", "account-snapshots/" + data.profileId(), {}, snapshot, error) &&
        snapshot.value("profile").toObject().value("name").toString() == data.profileName() &&
        (data.type != AccountType::Yggdrasil || snapshot.value("local_auth").toBool(false));
    data.cacheState = cached ? CacheState::Cached : CacheState::NotCached;
    return cached;
}

void LocalYggdrasil::refreshAccountSnapshotStatus(AccountData& data)
{
    if (data.type == AccountType::MSA || data.type == AccountType::Yggdrasil)
        hasAccountSnapshot(data);
}

bool LocalYggdrasil::repairProfileConflict(const QString& profileId, const QString& profileName)
{
    QJsonObject profiles;
    QString error;
    if (!request("GET", "profiles?limit=200", {}, profiles, error))
        return false;
    const auto expectedUser = "snapshot-" + profileId;
    for (const auto& value : profiles.value("items").toArray()) {
        const auto profile = value.toObject();
        const auto id = profile.value("id").toString();
        if (id.isEmpty()) continue;
        QJsonObject snapshot;
        QString snapshotError;
        if (!request("GET", "account-snapshots/" + id, {}, snapshot, snapshotError) || !snapshot.value("local_auth").toBool())
            continue;
        if (id == profileId) {
            if (profile.value("user_id").toString() == expectedUser) continue;
            QJsonObject ignored;
            QString deleteError;
            return request("DELETE", "profiles/" + id, {}, ignored, deleteError);
        }
        if (profile.value("name").toString().compare(profileName, Qt::CaseInsensitive) != 0)
            continue;
        QJsonObject ignored;
        QString deleteError;
        if (!request("DELETE", "profiles/" + id, {}, ignored, deleteError))
            return false;
        request("DELETE", "account-snapshots/" + id, {}, ignored, deleteError);
        return true;
    }
    return false;
}

bool LocalYggdrasil::createAccountSession(AccountData& data, AuthSessionPtr session, QString& error)
{
    if (!hasAccountSnapshot(data)) {
        error = tr("No verified local snapshot is available for this account. Sign in online once with local caching enabled.");
        return false;
    }
    if (!AuthlibInjector::instance().checkCache()) {
        error = tr("Local authentication needs authlib-injector. Connect to the Internet and let account preparation finish first.");
        return false;
    }
    QJsonObject result;
    bool sessionCreated = request("POST", "account-snapshots/" + data.profileId() + "/session", "{}", result, error);
    if (!sessionCreated && error.contains("Identity or configuration conflict", Qt::CaseInsensitive) &&
        repairProfileConflict(data.profileId(), data.profileName())) {
        error.clear();
        sessionCreated = request("POST", "account-snapshots/" + data.profileId() + "/session", "{}", result, error);
    }
    if (!sessionCreated)
        return false;
    if (!session->useLocalYggdrasil(result, data.profileId(), apiUrl())) {
        error = tr("The local authentication service returned an invalid session.");
        return false;
    }
    return true;
}
