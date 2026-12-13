// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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

#include "ImgurAPI.h"

#include <QFile>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include "BuildConfig.h"
#include "net/RPCSink.h"
#include "net/RawHeaderProxy.h"

namespace ImgurAPI {
namespace {
Result<QJsonObject> responseData(const QByteArray& response)
{
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(response, &error);
    if (error.error != QJsonParseError::NoError)
        return std::unexpected(QObject::tr("Invalid Imgur response: %1").arg(error.errorString()));
    const auto object = doc.object();
    const auto data = object.value("data").toObject();
    if (!object.value("success").toBool() || data.value("id").toString().isEmpty())
        return std::unexpected(QObject::tr("Imgur did not return a successful upload ID."));
    return data;
}

template<typename T>
std::pair<Net::Request::Ptr, T*> post(const QString& endpoint, Net::Request::PostData payload,
                                      typename Net::RPC::Sink<T>::ParseFunc parse)
{
    auto request = Net::Request::makeCustomRequest({ .method = Net::HttpMethod::Post,
                                                     .url = QUrl(BuildConfig.IMGUR_BASE_URL + endpoint),
                                                     .data = std::move(payload) });
    auto sink = std::make_unique<Net::RPC::Sink<T>>(std::move(parse));
    auto* result = sink->result();
    request->setSink(std::move(sink));
    QList<Net::HeaderPair> headers{
        { "Authorization", QString("Client-ID %1").arg(BuildConfig.IMGUR_CLIENT_ID).toUtf8() },
        { "Accept", "application/json" }
    };
    if (endpoint == "album")
        headers.append(Net::HeaderPair{ "Content-Type", "application/x-www-form-urlencoded" });
    request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(std::move(headers)));
    return { request, result };
}
}

std::pair<Net::Request::Ptr, QString*> makeUpload(ScreenShot::Ptr shot)
{
    Net::Request::MultiPartFactory payload = [shot]() -> Result<QHttpMultiPart*> {
        auto body = std::make_unique<QHttpMultiPart>(QHttpMultiPart::FormDataType);
        auto* file = new QFile(shot->m_file.absoluteFilePath(), body.get());
        if (!file->open(QIODevice::ReadOnly))
            return std::unexpected(QObject::tr("Could not open file %1 for reading: %2").arg(file->fileName(), file->errorString()));
        QHttpPart image;
        image.setBodyDevice(file);
        image.setHeader(QNetworkRequest::ContentTypeHeader, "image/png");
        image.setHeader(QNetworkRequest::ContentDispositionHeader, R"(form-data; name="image"; filename="screenshot.png")");
        body->append(image);
        QHttpPart type;
        type.setHeader(QNetworkRequest::ContentDispositionHeader, R"(form-data; name="type")");
        type.setBody("file");
        body->append(type);
        QHttpPart title;
        title.setHeader(QNetworkRequest::ContentDispositionHeader, R"(form-data; name="title")");
        title.setBody(shot->m_file.baseName().toUtf8());
        body->append(title);
        return body.release();
    };
    return post<QString>("image", std::move(payload), [shot](const QByteArray& response) -> Result<QString> {
        auto data = responseData(response);
        if (!data)
            return std::unexpected(data.error());
        const auto link = data->value("link").toString();
        const QUrl url(link, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "https" && url.scheme() != "http"))
            return std::unexpected(QObject::tr("Imgur did not return an image link."));
        shot->m_imgurId = data->value("id").toString();
        shot->m_url = link;
        shot->m_imgurDeleteHash = data->value("deletehash").toString();
        return link;
    });
}

std::pair<Net::Request::Ptr, AlbumResult*> makeAlbum(const QList<ScreenShot::Ptr>& screenshots)
{
    // Classic constructs this action before the image requests have run.
    Net::Request::ByteArrayFactory payload = [screenshots]() -> Result<QByteArray> {
        QByteArray form("title=Minecraft%20Screenshots&privacy=hidden");
        if (screenshots.isEmpty())
            return std::unexpected(QObject::tr("No screenshots selected."));
        for (const auto& shot : screenshots) {
            if (!shot || shot->m_imgurDeleteHash.isEmpty())
                return std::unexpected(QObject::tr("Missing upload result for an album image."));
            form += "&deletehashes=" + QUrl::toPercentEncoding(shot->m_imgurDeleteHash);
        }
        return form;
    };
    return post<AlbumResult>("album", std::move(payload), [](const QByteArray& response) -> Result<AlbumResult> {
        auto data = responseData(response);
        if (!data)
            return std::unexpected(data.error());
        return AlbumResult{ data->value("deletehash").toString(), data->value("id").toString() };
    });
}
}  // namespace ImgurAPI
