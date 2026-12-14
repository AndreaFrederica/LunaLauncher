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

#include "UnifiedPassMetaStep.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>

#include "Application.h"
#include "net/NetUtils.h"

UnifiedPassMetaStep::UnifiedPassMetaStep(AccountData* data) : AuthStep(data) {}

void UnifiedPassMetaStep::abort()
{ if (m_task) { disconnect(m_task.get(), nullptr, this, nullptr); m_task->abort(); } }

QString UnifiedPassMetaStep::describe()
{
    return tr("Fetching UnifiedPass server metadata");
}

void UnifiedPassMetaStep::perform()
{
    const QUrl url(m_data->unifiedPassConfig.discoveryUrl(), QUrl::StrictMode);
    if (url.isEmpty() || !url.isValid()) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Invalid UnifiedPass server ID or HTTPS metadata URL"));
        return;
    }

    auto headers = QList<Net::HeaderPair>{ { "Accept", "application/json" } };

    auto [request, response] = Net::Request::makeByteArray(url);
    m_request = request;
    m_response = std::shared_ptr<QByteArray>(response, [](QByteArray*) {});
    m_request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(headers));

    m_task.reset(new NetJob("UnifiedPassMetaStep", APPLICATION->network()));
    m_task->setAskRetry(false);
    m_task->addNetAction(m_request);

    connect(m_task.get(), &Task::finished, this, &UnifiedPassMetaStep::onRequestDone);
    m_task->start();
}

void UnifiedPassMetaStep::onRequestDone()
{
    if (m_request->error() != QNetworkReply::NoError) {
        qWarning() << "UnifiedPass meta request failed:" << m_request->errorString();
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Could not read UnifiedPass server metadata: %1").arg(m_request->errorString()));
        return;
    }

    processMetaResponse(*m_response);
}

void UnifiedPassMetaStep::processMetaResponse(QByteArray& data)
{
    QJsonParseError jsonError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &jsonError);

    if (jsonError.error != QJsonParseError::NoError) {
        qWarning() << "Failed to parse UnifiedPass meta response:" << jsonError.errorString();
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("UnifiedPass returned invalid server metadata"));
        return;
    }

    auto obj = doc.object();

    if (!doc.isObject() || obj.contains("error") || obj.isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Invalid UnifiedPass metadata"));
        return;
    }

    const auto meta = obj.value("meta").toObject();
    auto config = m_data->unifiedPassConfig;
    const QUrl root(obj.value("apiRoot").toString(), QUrl::StrictMode);
    const QUrl source(config.discoveryUrl());
    if (!root.isValid() || !config.validRoot(root.toString()) || root.host() != source.host() ||
        root.port(443) != source.port(443)) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Invalid UnifiedPass metadata or API root"));
        return;
    }
    config.apiRoot = root.toString();
    config.serverName = meta.value("serverName").toString();
    config.serverIP = meta.value("serverIP").toString();
    config.jarHash = obj.value("jarHash").toString();
    m_data->unifiedPassConfig = config;
    emit finished(AccountTaskState::STATE_WORKING, tr("Server metadata fetched"));
}
