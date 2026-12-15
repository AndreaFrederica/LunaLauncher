// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "YggdrasilAuthStep.h"
#include "YggdrasilResponse.h"
#include "minecraft/auth/YggdrasilAddress.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>

#include "Application.h"

YggdrasilAuthStep::YggdrasilAuthStep(AccountData* data, RequestType type) : AuthStep(data), m_requestType(type) {}

void YggdrasilAuthStep::abort()
{
    if (m_request) {
        disconnect(m_request.get(), nullptr, this, nullptr);
        m_request->abort();
    }
}

QString YggdrasilAuthStep::describe()
{
    switch (m_requestType) {
        case RequestType::Authenticate:
            return tr("Logging in with Yggdrasil account");
        case RequestType::Refresh:
            return tr("Refreshing Yggdrasil token");
        case RequestType::Validate:
            return tr("Validating Yggdrasil token");
        default:
            return QString();
    }
}

QUrl YggdrasilAuthStep::getAuthServerEndpoint(const QString& endpoint) const
{
    return YggdrasilAddress::endpoint(m_data->yggdrasilConfig.authServerUrl, endpoint);
}
QUrl YggdrasilAuthStep::getSessionServerEndpoint(const QString& endpoint) const
{
    return YggdrasilAddress::endpoint(m_data->yggdrasilConfig.sessionServerUrl, endpoint);
}

void YggdrasilAuthStep::perform()
{
    QUrl url;
    QByteArray requestBody;

    switch (m_requestType) {
        case RequestType::Authenticate: {
            QString endpoint = m_data->yggdrasilConfig.authenticateEndpoint.isEmpty()
                ? "/authserver/authenticate"
                : m_data->yggdrasilConfig.authenticateEndpoint;
            url = getAuthServerEndpoint(endpoint);
            QString username = m_data->yggdrasilToken.extra["username"].toString();
            QString password = m_data->yggdrasilToken.extra["credentials"].toString();
            QString clientToken = m_data->yggdrasilToken.extra["clientToken"].toString();

            QJsonObject reqObj;
            QJsonObject agentObj;
            agentObj["name"] = "Minecraft";
            agentObj["version"] = 1;
            reqObj["agent"] = agentObj;
            reqObj["username"] = username;
            reqObj["password"] = password;
            if (!clientToken.isEmpty()) {
                reqObj["clientToken"] = clientToken;
            }
            reqObj["requestUser"] = true;

            requestBody = QJsonDocument(reqObj).toJson(QJsonDocument::Compact);

            qDebug() << "Yggdrasil authenticate request to:" << url.toString();
            break;
        }
        case RequestType::Refresh: {
            QString accessToken = m_data->yggdrasilToken.token;
            QString clientToken = m_data->yggdrasilToken.extra["clientToken"].toString();

            {
                // Standard Yggdrasil token refresh
                QString endpoint = m_data->yggdrasilConfig.refreshEndpoint.isEmpty()
                    ? "/authserver/refresh"
                    : m_data->yggdrasilConfig.refreshEndpoint;
                url = endpoint.startsWith("/sessionserver/") ? getSessionServerEndpoint(endpoint) : getAuthServerEndpoint(endpoint);

                QJsonObject reqObj;
                reqObj["accessToken"] = accessToken;
                if (!clientToken.isEmpty()) {
                    reqObj["clientToken"] = clientToken;
                }
                const auto selected = m_data->yggdrasilToken.extra.value("pendingSelectedProfile").toJsonObject();
                if (!selected.isEmpty()) reqObj["selectedProfile"] = selected;
                // Note: requestUser is NOT part of the standard Yggdrasil refresh endpoint
                // It's only used in authenticate endpoint

                requestBody = QJsonDocument(reqObj).toJson(QJsonDocument::Compact);
                qDebug() << "Yggdrasil refresh request to:" << url.toString();
            }
            break;
        }
        case RequestType::Validate: {
            QString endpoint = m_data->yggdrasilConfig.validateEndpoint.isEmpty()
                ? "/authserver/validate"
                : m_data->yggdrasilConfig.validateEndpoint;
            url = endpoint.startsWith("/sessionserver/") ? getSessionServerEndpoint(endpoint) : getAuthServerEndpoint(endpoint);
            QString accessToken = m_data->yggdrasilToken.token;

            QJsonObject reqObj;
            reqObj["accessToken"] = accessToken;
            if (!m_data->yggdrasilToken.extra["clientToken"].toString().isEmpty()) {
                reqObj["clientToken"] = m_data->yggdrasilToken.extra["clientToken"].toString();
            }

            requestBody = QJsonDocument(reqObj).toJson(QJsonDocument::Compact);
            break;
        }
    }

    const QByteArray contentType = "application/json";
    auto headers = QList<Net::HeaderPair>{ { "Content-Type", contentType }, { "Accept", "application/json" } };

    auto [request, response] = Net::Request::makeByteArray(url, requestBody);
    m_request = request;
    m_response = std::shared_ptr<QByteArray>(response, [](QByteArray*) {});
    m_request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(headers));

    // NetJob retries failed downloads, even with retry prompts disabled. Never
    // replay a password or a rotating refresh token after a provider rejection.
    m_request->setNetwork(APPLICATION->network());
    connect(m_request.get(), &Task::finished, this, &YggdrasilAuthStep::onRequestDone);
    m_request->start();
}

void YggdrasilAuthStep::onRequestDone()
{
    // A reachable provider rejecting credentials is an authentication failure.
    // Treating HTTP 401/403 as an offline outage would incorrectly offer a stale
    // cached session for a mistyped or revoked third-party account.
    const auto status = m_request->replyStatusCode();
    if (status == 429) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("The provider has limited requests (HTTP 429). Wait before trying again."));
        return;
    }
    if ((status == 401 || status == 403) && m_requestType != RequestType::Validate) {
        // Never forward arbitrary provider text. Some servers echo request fields.
        const auto body = QJsonDocument::fromJson(*m_response).object();
        const auto message = body.value("errorMessage").toString(body.value("message").toString());
        QString reason;
        if (m_requestType == RequestType::Refresh) {
            reason = tr("Yggdrasil session refresh rejected (HTTP %1). Sign in again.");
        } else if (message.contains("too many", Qt::CaseInsensitive) || message.contains(QStringLiteral("频繁")) ||
                   message.contains(QStringLiteral("次数过多")) || message.contains("rate limit", Qt::CaseInsensitive)) {
            reason = tr("The provider has limited login attempts (HTTP %1). Wait before trying again.");
        } else if (message.contains("two-factor", Qt::CaseInsensitive) || message.contains(QStringLiteral("二步验证"))) {
            reason = tr("This provider requires additional verification (HTTP %1). Check the account security settings.");
        } else if (message.contains("Invalid credentials", Qt::CaseInsensitive) || message.contains(QStringLiteral("密码错误")) ||
                   message.contains(QStringLiteral("密码不正确")) || message.contains(QStringLiteral("密码有误")) || message.contains("invalid password", Qt::CaseInsensitive)) {
            reason = tr("The provider rejected the login credentials (HTTP %1). Check the login name and password required by this provider.");
        } else if (message.contains(QStringLiteral("封禁")) || message.contains("banned", Qt::CaseInsensitive)) {
            reason = tr("The provider reports that this account is suspended (HTTP %1).");
        } else if (message.contains(QStringLiteral("验证邮箱")) || message.contains("verify your email", Qt::CaseInsensitive)) {
            reason = tr("The provider requires email verification (HTTP %1).");
        } else if (body.isEmpty()) {
            reason = tr("Login returned HTTP %1 without a Yggdrasil error object. Check the server address and network.");
        } else {
            reason = tr("Yggdrasil password login was rejected by the provider (HTTP %1).");
        }
        emit finished(AccountTaskState::STATE_FAILED_HARD, reason.arg(status));
        return;
    }
    if (status == 404 || status == 405) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT,
                      tr("Yggdrasil authentication endpoint returned HTTP %1. Check the server URL and endpoint settings.").arg(status));
        return;
    }
    m_networkError = AuthNetworkError::classify(m_request->error(), m_request->replyStatusCode());
    if (m_networkError.kind != AuthNetworkError::Kind::None) {
        qWarning() << "Yggdrasil API request failed:" << m_request->errorString();
        if (!m_networkError.offline()) {
            emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Yggdrasil request failed: %1").arg(m_request->errorString()));
            return;
        }
        emit finished(AccountTaskState::STATE_OFFLINE,
                     tr("Yggdrasil authentication server is unavailable: %1").arg(m_request->errorString()));
        return;
    }

    if (m_requestType == RequestType::Validate) {
        if (m_request->replyStatusCode() == 204)
            emit finished(AccountTaskState::STATE_WORKING, tr("Token is valid"));
        else
            emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Unexpected validation status: %1").arg(m_request->replyStatusCode()));
        return;
    }

    if (m_requestType == RequestType::Authenticate) {
        processAuthenticateResponse(*m_response);
    } else if (m_requestType == RequestType::Refresh) {
        processRefreshResponse(*m_response);
    }
}

void YggdrasilAuthStep::processAuthenticateResponse(QByteArray& data)
{
    QJsonParseError jsonError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &jsonError);

    if (jsonError.error != QJsonParseError::NoError) {
        qWarning() << "Failed to parse authenticate response:" << jsonError.errorString();
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Failed to parse authenticate response"));
        return;
    }

    auto obj = doc.object();


    // Check for error
    if (obj.contains("error")) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("The provider rejected the login."));
        return;
    }

    if (!YggdrasilResponse::apply(obj, m_data->yggdrasilToken, m_data->minecraftProfile, false)) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Incomplete login response or invalid Minecraft profile"));
        return;
    }
    m_data->yggdrasilConfig.tokenType = YggdrasilTokenType::Standard;
    emit finished(AccountTaskState::STATE_WORKING, m_data->minecraftProfile.id.isEmpty() ? tr("Profile selection required") : tr("Authentication succeeded"));
}

void YggdrasilAuthStep::processRefreshResponse(QByteArray& data)
{
    QJsonParseError jsonError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &jsonError);

    if (jsonError.error != QJsonParseError::NoError) {
        qWarning() << "Failed to parse refresh response:" << jsonError.errorString();
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Failed to parse refresh response"));
        return;
    }

    auto obj = doc.object();

    // Check for error (OAuth uses "error" field, Yggdrasil uses "error" and "errorMessage")
    if (obj.contains("error")) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("The provider rejected the session refresh."));
        return;
    }

    if (!YggdrasilResponse::apply(obj, m_data->yggdrasilToken, m_data->minecraftProfile, true)) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Invalid token refresh response or mismatched Minecraft profile"));
        return;
    }
    emit finished(AccountTaskState::STATE_WORKING, tr("Token refreshed"));
}
