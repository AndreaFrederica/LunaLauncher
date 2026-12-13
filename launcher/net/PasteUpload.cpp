// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Lenny McLennington <lenny@sneed.church>
 *  Copyright (C) 2022 Swirl <swurl@swurl.xyz>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "PasteUpload.h"

#include <QDateTime>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "logs/AnonymizeLog.h"
#include "net/RPCSink.h"
#include "net/RawHeaderProxy.h"

namespace PasteUpload {
QString Type::defaultBase() const
{
    switch (value()) {
        case NullPointer: return "https://0x0.st";
        case Hastebin: return "https://hst.sh";
        case PasteGG: return "https://paste.gg";
        case Mclogs: return "https://api.mclo.gs";
        default: return {};
    }
}

QString Type::endpointPath() const
{
    switch (value()) {
        case Hastebin: return "/documents";
        case PasteGG: return "/api/v1/pastes";
        case Mclogs: return "/1/log";
        default: return {};
    }
}

QString truncateLogForMclogs(const QString& logContent)
{
    QStringList lines = logContent.split("\n");
    if (lines.size() > MaxMclogsLines) {
        QString truncatedLog = lines.mid(0, InitialMclogsLines).join("\n");
        truncatedLog +=
            "\n\n\n\n\n\n\n\n\n\n"
            "------------------------------------------------------------\n"
            "----------------------- Log truncated ----------------------\n"
            "------------------------------------------------------------\n"
            "----- Middle portion omitted to fit mclo.gs size limits ----\n"
            "------------------------------------------------------------\n"
            "\n\n\n\n\n\n\n\n\n\n";
        truncatedLog += lines.mid(lines.size() - FinalMclogsLines).join("\n");
        return truncatedLog;
    }
    return logContent;
}

namespace {
bool isHttpUrl(const QUrl& url)
{
    return url.isValid() && !url.host().isEmpty() && (url.scheme() == "https" || url.scheme() == "http");
}

Result<QString> parseLink(Type type, const QString& base, const QUrl& url, const QByteArray& response)
{
    QString link;
    if (type.value() == Type::NullPointer) {
        link = QString::fromUtf8(response).trimmed();
    } else {
        QJsonParseError error;
        const auto doc = QJsonDocument::fromJson(response, &error);
        if (error.error != QJsonParseError::NoError)
            return std::unexpected(QObject::tr("Failed to parse response from %1 server: expected JSON but got an invalid response. Error: %2")
                                       .arg(type.toString(), error.errorString()));
        const auto obj = doc.object();
        switch (type.value()) {
            case Type::Hastebin: {
                const auto key = obj.value("key").toString().trimmed();
                if (!key.isEmpty())
                    link = base + "/" + key;
                break;
            }
            case Type::Mclogs:
                if (obj.value("success").isBool()) {
                    if (!obj.value("success").toBool())
                        return std::unexpected(QObject::tr("Error: %1 returned an error: %2").arg(url.toString(), obj.value("error").toString()));
                    link = obj.value("url").toString().trimmed();
                }
                break;
            case Type::PasteGG: {
                const auto status = obj.value("status").toString();
                if (!status.isEmpty() && status != "success")
                    return std::unexpected(QObject::tr("Error: %1 returned an error code: %2\nError message: %3")
                                               .arg(url.toString(), obj.value("error").toString(), obj.value("message").toString("none")));
                const auto id = obj.value("result").toObject().value("id").toString().trimmed();
                if (status == "success" && !id.isEmpty())
                    link = base + "/p/anonymous/" + id;
                break;
            }
            default: break;
        }
    }
    if (!isHttpUrl(QUrl(link, QUrl::StrictMode)))
        return std::unexpected(QObject::tr("Error: %1 returned a malformed response body").arg(url.toString()));
    return link;
}
}  // namespace

std::pair<Net::Request::Ptr, QString*> Type::make(QString log, QString baseUrl) const
{
    if (baseUrl.isEmpty())
        baseUrl = defaultBase();
    while (baseUrl.endsWith('/'))
        baseUrl.chop(1);
    if (!isValid() || !isHttpUrl(QUrl(baseUrl)))
        return { Net::Request::Ptr(nullptr), static_cast<QString*>(nullptr) };
    const QUrl url = value() == PasteGG && baseUrl == defaultBase() ? QUrl("https://api.paste.gg/v1/pastes")
                                                                    : QUrl(baseUrl + endpointPath());
    anonymizeLog(log);
    Net::Request::PostData body;
    QByteArray contentType;
    switch (value()) {
        case NullPointer:
            body = Net::Request::MultiPartFactory([bytes = log.toUtf8()]() -> Result<QHttpMultiPart*> {
                auto* multipart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
                QHttpPart file;
                file.setBody(bytes);
                file.setHeader(QNetworkRequest::ContentTypeHeader, "text/plain");
                file.setHeader(QNetworkRequest::ContentDispositionHeader, R"(form-data; name="file"; filename="log.txt")");
                multipart->append(file);
                return multipart;
            });
            break;
        case Hastebin:
            contentType = "text/plain";
            body = log.toUtf8();
            break;
        case Mclogs:
            contentType = "application/x-www-form-urlencoded";
            body = QByteArray("content=") + QUrl::toPercentEncoding(log);
            break;
        case PasteGG: {
            contentType = "application/json";
            const QJsonObject content{ { "format", "text" }, { "value", log } };
            const QJsonObject file{ { "name", "log.txt" }, { "content", content } };
            const QJsonObject paste{ { "files", QJsonArray{ file } },
                                     { "expires", QDateTime::currentDateTimeUtc().addDays(100).toString(Qt::ISODate) } };
            body = QJsonDocument(paste).toJson(QJsonDocument::Compact);
            break;
        }
        case Invalid: return { Net::Request::Ptr(nullptr), static_cast<QString*>(nullptr) };
    }

    auto request = Net::Request::makeCustomRequest({ .method = Net::HttpMethod::Post, .url = url, .data = std::move(body) });
    auto sink = std::make_unique<Net::RPC::Sink<QString>>(
        [type = *this, baseUrl, url](const QByteArray& bytes) { return parseLink(type, baseUrl, url, bytes); }, QList<int>{ 200, 201 });
    auto* link = sink->result();
    request->setSink(std::move(sink));
    if (!contentType.isEmpty())
        request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{ { "Content-Type", contentType } }));
    return { std::move(request), link };
}
}  // namespace PasteUpload
