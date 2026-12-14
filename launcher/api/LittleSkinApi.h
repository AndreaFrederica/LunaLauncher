// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QUrlQuery>
#include "Application.h"
#include "minecraft/auth/AccountList.h"
#include "minecraft/auth/MinecraftAccount.h"
#include "tasks/Task.h"

namespace LittleSkin {
struct Route {
    QString name, method, path, fields;
};
inline const QList<Route> routes{ { "announcements", "GET", "announcements/", "" },
                                  { "premium", "GET", "premium-verification/", "" },
                                  { "profiles", "GET", "yggdrasil/sessionserver/session/minecraft/profiles", "" },
                                  { "user", "GET", "user", "" },
                                  { "notifications", "GET", "user/notifications", "page" },
                                  { "notifications.read", "POST", "user/notifications/{id}", "" },
                                  { "players", "GET", "players", "" },
                                  { "players.create", "POST", "players", "name" },
                                  { "players.rename", "PUT", "players/{id}/name", "name" },
                                  { "players.delete", "DELETE", "players/{id}", "" },
                                  { "players.equip", "PUT", "players/{id}/textures", "skin cape" },
                                  { "players.clear", "DELETE", "players/{id}/textures", "type" },
                                  { "closet", "GET", "closet", "category page perPage q" },
                                  { "closet.add", "POST", "closet", "tid name" },
                                  { "closet.rename", "PUT", "closet/{id}", "name" },
                                  { "closet.remove", "DELETE", "closet/{id}", "" } };
class RequestTask final : public Task {
   public:
    RequestTask(MinecraftAccountPtr owner, Route endpoint, QJsonObject parameters) : account(owner), route(endpoint), args(parameters)
    {
        setAbortable(true);
    }
    QJsonValue result;
    bool abort() override
    {
        if (!isRunning())
            return false;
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
        if (route.path.contains("{id}")) {
            const auto id = args.value("id").toString();
            if (!QRegularExpression("^[a-zA-Z0-9_-]{1,80}$").match(id).hasMatch())
                return emitFailed(tr("Invalid LittleSkin resource ID"));
            route.path.replace("{id}", id);
        }
        for (const auto& key : route.fields.split(' ', Qt::SkipEmptyParts)) {
            const auto value = args.value(key);
            if (value.isUndefined() && (route.method == "GET" || route.name == "players.equip"))
                continue;
            if (key == "type") {
                if (value != "skin" && value != "cape")
                    return emitFailed(tr("Choose skin or cape"));
                body[key] = QJsonArray{ value };
            } else if (key == "name" || key == "category" || key == "q") {
                if (value.toString().trimmed().isEmpty())
                    return emitFailed(tr("Missing LittleSkin field %1").arg(key));
                body[key] = value;
            } else {
                const int n = value.toVariant().toString().toInt();
                if (n <= 0 || (key == "perPage" && n > 100))
                    return emitFailed(tr("Invalid LittleSkin field %1").arg(key));
                body[key] = n;
            }
        }
        if (route.name == "players.equip" && body.isEmpty())
            return emitFailed(tr("Specify a skin or cape ID"));
        if (account && (account->accountData()->littleSkinOAuth.token.isEmpty() ||
                        (account->accountData()->littleSkinOAuth.notAfter.isValid() &&
                         account->accountData()->littleSkinOAuth.notAfter <= QDateTime::currentDateTimeUtc().addSecs(60))))
            return refresh();
        send(false);
    }
    void refresh()
    {
        if (refreshed || account->accountData()->littleSkinOAuth.refresh_token.isEmpty())
            return emitFailed(tr("Sign in with LittleSkin again"));
        refreshed = true;
        send(true);
    }
    void send(bool renewing)
    {
        QUrl url(renewing ? QStringLiteral("https://open.littleskin.cn/oauth/token") : "https://littleskin.cn/api/" + route.path);
        QByteArray payload;
        const bool formBody = route.name == "players.rename" || route.name == "players.equip" || route.name == "players.clear" ||
                              route.name == "closet.add" || route.name == "closet.rename" || route.name == "closet.remove" ||
                              route.name == "notifications.read";
        if (renewing) {
            auto* data = account->accountData();
            payload = "grant_type=refresh_token&client_id=" + QUrl::toPercentEncoding(data->yggdrasilConfig.oauthClientId) +
                      "&refresh_token=" + QUrl::toPercentEncoding(data->littleSkinOAuth.refresh_token);
        } else if (route.method == "GET") {
            QUrlQuery query;
            for (auto it = body.begin(); it != body.end(); ++it)
                query.addQueryItem(it.key(), it.value().toVariant().toString());
            if (!query.isEmpty())
                url.setQuery(query.query(QUrl::FullyEncoded).replace("+", "%2B"), QUrl::StrictMode);
        } else if (formBody) {
            QUrlQuery form;
            for (auto it = body.begin(); it != body.end(); ++it) {
                if (it.value().isArray())
                    for (const auto& item : it.value().toArray())
                        form.addQueryItem(it.key() + "[]", item.toVariant().toString());
                else
                    form.addQueryItem(it.key(), it.value().toVariant().toString());
            }
            payload = form.query(QUrl::FullyEncoded).toUtf8().replace("+", "%2B");
        } else
            payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QNetworkRequest request(url);
        request.setTransferTimeout(30000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setRawHeader("Accept", "application/json");
        request.setRawHeader("Content-Type", (renewing || formBody) ? "application/x-www-form-urlencoded" : "application/json");
        if (!renewing && account)
            request.setRawHeader("Authorization", "Bearer " + account->accountData()->littleSkinOAuth.token.toUtf8());
        auto manager = APPLICATION->network();
        reply = renewing ? manager->post(request, payload)
                         : route.method == "GET" ? manager->get(request)
                                                  : manager->sendCustomRequest(request, route.method.toLatin1(), payload);
        connect(reply.data(), &QNetworkReply::finished, reply.data(), &QObject::deleteLater);
        connect(reply.data(), &QNetworkReply::finished, this, [this, renewing] {
            if (!isRunning() || !reply)
                return;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 401 && account && !renewing && !refreshed)
                return refresh();
            if (status < 200 || status >= 300 || reply->error() != QNetworkReply::NoError)
                return emitFailed(tr("LittleSkin %1 failed (HTTP %2)").arg(renewing ? QStringLiteral("OAuth") : route.name).arg(status));
            const auto doc = QJsonDocument::fromJson(reply->readAll());
            const auto obj = doc.object();
            if (renewing) {
                const auto access = obj.value("access_token").toString();
                const auto ttl = obj.value("expires_in").toInt();
                if (access.isEmpty() || ttl <= 0)
                    return emitFailed(tr("Invalid LittleSkin OAuth response"));
                auto& token = account->accountData()->littleSkinOAuth;
                const auto next = obj.value("refresh_token").toString();
                token.token = access;
                if (!next.isEmpty())
                    token.refresh_token = next;
                token.issueInstant = QDateTime::currentDateTimeUtc();
                token.notAfter = token.issueInstant.addSecs(ttl);
                token.validity = Validity::Certain;
                if (!APPLICATION->accounts()->saveList())
                    return emitFailed(tr("Could not save refreshed LittleSkin account"));
                return send(false);
            }
            if ((doc.isNull() && status != 204) || obj.value("code").toInt() != 0)
                return emitFailed(tr("LittleSkin rejected %1").arg(route.name));
            result = doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(obj);
            if (account && route.method != "GET")
                account->changed();
            emitSucceeded();
        });
    }
    MinecraftAccountPtr account;
    Route route;
    QJsonObject args, body;
    QPointer<QNetworkReply> reply;
    bool refreshed = false;
};
}  // namespace LittleSkin
