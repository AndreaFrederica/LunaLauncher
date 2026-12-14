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

#include "UnifiedPassAuthStep.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>

#include "Application.h"
#include "minecraft/auth/YggdrasilAddress.h"
#include "YggdrasilResponse.h"

UnifiedPassAuthStep::UnifiedPassAuthStep(AccountData* data, RequestType type) : AuthStep(data), m_requestType(type) {}

void UnifiedPassAuthStep::abort()
{
    m_aborted = true;
    if (m_task) {
        disconnect(m_task.get(), nullptr, this, nullptr);
        m_task->abort();
    }
}

QString UnifiedPassAuthStep::describe()
{
    switch (m_requestType) {
        case RequestType::Authenticate:
            return tr("Logging in with UnifiedPass account");
        case RequestType::Refresh:
            return tr("Refreshing UnifiedPass token");
        case RequestType::Validate:
            return tr("Validating UnifiedPass token");
        default:
            return QString();
    }
}

void UnifiedPassAuthStep::perform()
{
    if (m_aborted)
        return;
    auto& token = m_data->unifiedPassToken;
    const auto client = token.extra.value("clientToken").toString();
    const bool pendingSelection = token.extra.contains("pendingSelectedProfile");
    if (m_requestType != RequestType::Authenticate &&
        (token.token.isEmpty() || client.isEmpty() ||
         (parseMinecraftUuid(m_data->minecraftProfile.id).isNull() && !pendingSelection))) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("Please sign in to UnifiedPass again."));
        return;
    }
    const auto& root = m_data->unifiedPassConfig.apiRoot;
    if (!UnifiedPassServerConfig::validRoot(root)) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Missing UnifiedPass API root"));
        return;
    }
    QJsonObject payload;
    if (!client.isEmpty())
        payload["clientToken"] = client;
    QString path;
    if (m_requestType == RequestType::Authenticate) {
        path = "authserver/authenticate";
        payload["username"] = token.extra.take("username").toString();
        payload["password"] = token.extra.take("credentials").toString();
    } else {
        path = m_requestType == RequestType::Validate ? "authserver/validate" : "authserver/refresh";
        payload["accessToken"] = token.token;
    }
    if (m_requestType != RequestType::Validate)
        payload["requestUser"] = true;
    if (m_requestType == RequestType::Refresh && token.extra.contains("pendingSelectedProfile"))
        payload["selectedProfile"] = token.extra.value("pendingSelectedProfile").toJsonObject();
    const auto url = YggdrasilAddress::endpoint(root, path);
    const auto requestBody = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    auto headers = QList<Net::HeaderPair>{ { "Content-Type", "application/json" }, { "Accept", "application/json" } };

    auto [request, response] = Net::Request::makeByteArray(url, requestBody);
    m_request = request;
    m_response = std::shared_ptr<QByteArray>(response, [](QByteArray*) {});
    m_request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(headers));

    m_task.reset(new NetJob("UnifiedPassAuthStep", APPLICATION->network()));
    m_task->setAskRetry(false);
    m_task->addNetAction(m_request);

    connect(m_task.get(), &Task::finished, this, &UnifiedPassAuthStep::onRequestDone);
    m_task->start();
}

void UnifiedPassAuthStep::onRequestDone()
{
    const int status = m_request->replyStatusCode();
    const auto obj = QJsonDocument::fromJson(*m_response).object();
    const bool validating = m_requestType == RequestType::Validate;
    if (status == 403) {
        if (validating) {
            // Leave the finished NetJob callback before replacing its request.
            m_requestType = RequestType::Refresh;
            QMetaObject::invokeMethod(this, &UnifiedPassAuthStep::perform, Qt::QueuedConnection);
            return;
        }
        emit finished(AccountTaskState::STATE_FAILED_HARD, m_requestType == RequestType::Refresh
            ? tr("UnifiedPass could not renew this session. Please sign in again.")
            : tr("UnifiedPass login failed: %1").arg(obj.value("errorMessage").toString().left(256)));
        return;
    }
    m_networkError = AuthNetworkError::classify(m_request->error(), status);
    if (m_networkError.kind != AuthNetworkError::Kind::None || status != (validating ? 204 : 200)) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, m_networkError.offline() ? m_networkError.description()
            : tr("UnifiedPass request failed (HTTP %1).").arg(status));
        return;
    }
    auto& token = m_data->unifiedPassToken;
    if (validating) {
        token.validity = Validity::Certain;
        emit finished(AccountTaskState::STATE_WORKING, tr("Token is valid"));
        return;
    }
    if (obj.contains("error") ||
        !YggdrasilResponse::apply(obj, token, m_data->minecraftProfile, m_requestType == RequestType::Refresh)) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Invalid UnifiedPass token or mismatched Minecraft profile."));
        return;
    }
    emit finished(AccountTaskState::STATE_WORKING, tr("UnifiedPass authentication succeeded"));
}
