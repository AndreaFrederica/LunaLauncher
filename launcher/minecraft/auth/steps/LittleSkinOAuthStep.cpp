#include "LittleSkinOAuthStep.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrlQuery>
#include "Application.h"

#include "net/RawHeaderProxy.h"

LittleSkinOAuthStep::LittleSkinOAuthStep(AccountData* data) : AuthStep(data)
{
    m_pollTimer.setSingleShot(true);
    connect(&m_pollTimer, &QTimer::timeout, this, &LittleSkinOAuthStep::pollToken);
    connect(&m_expiryTimer, &QTimer::timeout, this, [this] {
        m_pollTimer.stop();
        if (m_aborted)
            return;
        m_aborted = true;
        if (m_request)
            m_request->abort();
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin device authorization expired"));
    });
}
QString LittleSkinOAuthStep::describe()
{
    return tr("Authorizing with LittleSkin");
}
void LittleSkinOAuthStep::perform()
{
    if (m_data->yggdrasilConfig.oauthClientId.trimmed().isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin OAuth client ID is not configured"));
        return;
    }
    requestDeviceCode();
}
void LittleSkinOAuthStep::abort()
{
    if (m_aborted)
        return;
    m_aborted = true;
    m_pollTimer.stop();
    m_expiryTimer.stop();
    if (m_request)
        m_request->abort();
    if (m_profileRequest)
        m_profileRequest->abort();
}
void LittleSkinOAuthStep::startPost(const QUrl& url, const QByteArray& body)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setTransferTimeout(30000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Content-Type", "application/x-www-form-urlencoded");
    request.setRawHeader("Accept", "application/json");
    m_request = APPLICATION->network()->post(request, body);
    connect(m_request.data(), &QNetworkReply::finished, m_request.data(), &QObject::deleteLater);
    connect(m_request.data(), &QNetworkReply::finished, this, &LittleSkinOAuthStep::onPostDone);
}
void LittleSkinOAuthStep::requestDeviceCode()
{
    QUrlQuery form;
    form.addQueryItem("client_id", m_data->yggdrasilConfig.oauthClientId);
    form.addQueryItem("scope",
                      "openid offline_access User.Read Player.Read Player.ReadWrite Closet.Read Closet.ReadWrite Notification.Read "
                      "PremiumVerification.Read Yggdrasil.PlayerProfiles.Read Yggdrasil.MinecraftToken.Create Yggdrasil.Server.Join");
    startPost(QUrl("https://open.littleskin.cn/oauth/device_code"), form.query(QUrl::FullyEncoded).toUtf8().replace("+", "%2B"));
}
void LittleSkinOAuthStep::pollToken()
{
    if (m_aborted)
        return;
    QUrlQuery form;
    form.addQueryItem("client_id", m_data->yggdrasilConfig.oauthClientId);
    form.addQueryItem("grant_type", "urn:ietf:params:oauth:grant-type:device_code");
    form.addQueryItem("device_code", m_deviceCode);
    startPost(QUrl("https://open.littleskin.cn/oauth/token"), form.query(QUrl::FullyEncoded).toUtf8().replace("+", "%2B"));
}
void LittleSkinOAuthStep::onPostDone()
{
    if (m_aborted || !m_request)
        return;
    const auto status = m_request->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QJsonParseError parseError;
    auto doc = QJsonDocument::fromJson(m_request->readAll(), &parseError);
    auto obj = doc.object();
    if (status < 200 || status >= 300 || !doc.isObject()) {
        const auto error = obj.value("error").toString();
        if (!m_deviceCode.isEmpty() && (error == "authorization_pending" || error == "slow_down")) {
            if (error == "slow_down")
                m_interval += 5;
            m_pollTimer.start(m_interval * 1000);
            return;
        }
        m_expiryTimer.stop();
        emit finished(AccountTaskState::STATE_FAILED_HARD,
                      tr("LittleSkin OAuth failed (%1): %2")
                          .arg(error.isEmpty() ? QString::number(status) : error, obj.value("error_description").toString()));
        return;
    }
    if (m_deviceCode.isEmpty()) {
        m_deviceCode = obj.value("device_code").toString();
        const auto userCode = obj.value("user_code").toString();
        const auto expires = obj.value("expires_in").toInt();
        m_interval = qMax(1, obj.value("interval").toInt(5));
        const auto uri = obj.value("verification_uri_complete").toString(obj.value("verification_uri").toString());
        if (m_deviceCode.isEmpty() || userCode.isEmpty() || expires <= 0 ||
            QUrl(uri).adjusted(QUrl::RemoveQuery) != QUrl("https://open.littleskin.cn/oauth/link") || expires > 86400 ||
            m_interval > expires) {
            emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("LittleSkin returned an incomplete device authorization response"));
            return;
        }
        m_expiryTimer.setSingleShot(true);
        m_expiryTimer.start(expires * 1000);
        m_pollTimer.start(m_interval * 1000);
        emit authorizeWithBrowser(uri, userCode, expires);
        return;
    }
    m_expiryTimer.stop();
    m_oauthAccessToken = obj.value("access_token").toString();
    if (m_oauthAccessToken.isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin did not return an OAuth access token"));
        return;
    }
    m_data->littleSkinOAuth.issueInstant = QDateTime::currentDateTimeUtc();
    m_data->littleSkinOAuth.validity = Validity::Certain;
    const auto tokenLifetime = obj.value("expires_in").toInt();
    const auto refreshToken = obj.value("refresh_token").toString();
    m_data->littleSkinOAuth.refresh_token = refreshToken;
    m_data->littleSkinOAuth.notAfter = tokenLifetime > 0 ? m_data->littleSkinOAuth.issueInstant.addSecs(tokenLifetime) : QDateTime();
    fetchProfiles();
}
void LittleSkinOAuthStep::fetchProfiles()
{
    QUrl url("https://littleskin.cn/api/yggdrasil/sessionserver/session/minecraft/profiles");
    auto pair = Net::Request::makeByteArray(url);
    m_profileRequest = pair.first;
    m_response = pair.second;
    m_profileRequest->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{
        { "Accept", "application/json" }, { "Authorization", QString("Bearer %1").arg(m_oauthAccessToken).toUtf8() } }));
    m_task.reset(new NetJob("LittleSkinProfiles", APPLICATION->network()));
    m_task->setAskRetry(false);
    m_task->addNetAction(m_profileRequest);
    connect(m_task.get(), &Task::finished, this, &LittleSkinOAuthStep::onProfilesDone);
    m_task->start();
}
void LittleSkinOAuthStep::onProfilesDone()
{
    if (m_aborted)
        return;
    if (m_profileRequest->error() != QNetworkReply::NoError) {
        emit finished(AccountTaskState::STATE_FAILED_HARD,
                      tr("Could not read LittleSkin profiles: %1").arg(m_profileRequest->errorString()));
        return;
    }
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(*m_response, &error);
    if (error.error != QJsonParseError::NoError || !doc.isArray() || doc.array().isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin returned no usable profiles"));
        return;
    }
    m_data->yggdrasilToken.extra["availableProfiles"] = doc.array();
    m_data->littleSkinOAuth.token = m_oauthAccessToken;
    m_data->yggdrasilConfig.tokenType = YggdrasilTokenType::OAuth;
    emit finished(AccountTaskState::STATE_WORKING, tr("LittleSkin profiles loaded"));
}
