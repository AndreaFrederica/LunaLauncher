// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Application.h"
#include "minecraft/auth/YggdrasilAddress.h"
#include "tasks/Task.h"
#include <QJsonDocument>

namespace YggdrasilAddress {
class Probe final : public Task {
   public:
    Probe(QUrl url, bool check) : resolvedUrl(url), discovery(&data), checkJson(check)
    {
        setAbortable(true);
        data.yggdrasilConfig.authServerUrl = url.toString();
    }
    QUrl resolvedUrl;
    bool active = true;
    int status = 0;
    QString contentType;
    bool json = false;
    bool abort() override
    {
        if (!isRunning())
            return false;
        active = false;
        discovery.abort();
        if (reply) {
            disconnect(reply.data(), nullptr, this, nullptr);
            reply->abort();
        }
        emitAborted();
        return true;
    }

   private:
    void executeTask() override
    {
        if (!checkJson)
            return fetch();
        connect(&discovery, &AuthStep::finished, this, [this](AccountTaskState state, const QString& message) {
            if (!isRunning() || !active) return;
            if (state != AccountTaskState::STATE_WORKING)
                return emitFailed(message);
            resolvedUrl = QUrl(data.yggdrasilConfig.authServerUrl);
            fetch();
        });
        discovery.perform();
    }
    void fetch()
    {
        QNetworkRequest request(resolvedUrl);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(8000);
        reply = APPLICATION->network()->get(request);
        connect(reply.data(), &QNetworkReply::finished, reply.data(), &QObject::deleteLater);
        connect(reply.data(), &QNetworkReply::readyRead, this, [this] {
            const auto chunk = reply->readAll();
            if (body.size() < 1024 * 1024)
                body.append(chunk.left(1024 * 1024 - body.size()));
        });
        connect(reply.data(), &QNetworkReply::finished, this, [this] {
            if (!isRunning() || !active || !reply) return;
            status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
            if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300)
                return emitFailed(reply->errorString());
            json = QJsonDocument::fromJson(body).isObject();
            if (checkJson && !json)
                return emitFailed(tr("Authentication service did not return JSON metadata"));
            emitSucceeded();
        });
        QTimer::singleShot(8000, this, [this] {
            if (isRunning() && active && reply)
                reply->abort();
        });
    }
    AccountData data;
    Discover discovery;
    bool checkJson;
    QPointer<QNetworkReply> reply;
    QByteArray body;
};
}  // namespace YggdrasilAddress
