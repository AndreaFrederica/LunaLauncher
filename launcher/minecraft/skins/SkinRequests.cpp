// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2026 Trial97 <alexandru.tripon97@gmail.com>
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

#include "SkinRequests.h"

#include <QCoreApplication>
#include <QFile>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "Application.h"
#include "Exception.h"
#include "SkinList.h"
#include "SkinModel.h"
#include "minecraft/auth/Parsers.h"
#include "net/DummySink.h"
#include "net/NetJob.h"
#include "net/RPCSink.h"
#include "net/RawHeaderProxy.h"
#include "tasks/SequentialTask.h"

namespace {
bool isSkinUrl(const QUrl& url)
{
    return url.isValid() && (url.scheme() == "http" || url.scheme() == "https") && !url.host().isEmpty() && url.userInfo().isEmpty();
}

Net::Request::Ptr profileRequest(const QString& token, Net::Request::Spec spec)
{
    auto request = Net::Request::makeCustomRequest(spec);
    request->setLogCat(taskMCSkinsLogC);
    request->setSink(std::make_unique<Net::DummySink>());
    QList<Net::HeaderPair> headers{ { "Authorization", "Bearer " + token.toUtf8() } };
    if (spec.method == Net::HttpMethod::Put)
        headers.append(Net::HeaderPair{ "Content-Type", "application/json" });
    request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(std::move(headers)));
    return request;
}
}

Net::Request::Ptr makeSkinDeleteRequest(const QString& token)
{
    return profileRequest(token, { .method = Net::HttpMethod::Delete,
                                   .url = QUrl("https://api.minecraftservices.com/minecraft/profile/skins/active"),
                                   .status = QCoreApplication::translate("SkinDelete", "Deleting skin") });
}

Net::Request::Ptr makeSkinUploadRequest(const QString& token, const QString& path, const QString& variant)
{
    Net::Request::MultiPartFactory payload = [path, variant]() -> Result<QHttpMultiPart*> {
        auto multipart = std::make_unique<QHttpMultiPart>(QHttpMultiPart::FormDataType);
        auto* file = new QFile(path, multipart.get());
        if (!file->open(QIODevice::ReadOnly))
            return std::unexpected(QObject::tr("Could not open file %1 for reading: %2").arg(path, file->errorString()));
        QHttpPart skin;
        skin.setHeader(QNetworkRequest::ContentTypeHeader, "image/png");
        skin.setHeader(QNetworkRequest::ContentDispositionHeader, R"(form-data; name="file"; filename="skin.png")");
        skin.setBodyDevice(file);
        multipart->append(skin);
        QHttpPart model;
        model.setHeader(QNetworkRequest::ContentDispositionHeader, R"(form-data; name="variant")");
        model.setBody(variant.toUtf8());
        multipart->append(model);
        return multipart.release();
    };
    return profileRequest(token, { .method = Net::HttpMethod::Post,
                                   .url = QUrl("https://api.minecraftservices.com/minecraft/profile/skins"),
                                   .data = std::move(payload),
                                   .status = QCoreApplication::translate("SkinUpload", "Uploading skin") });
}

Net::Request::Ptr makeCapeChangeRequest(const QString& token, const QString& capeId)
{
    Net::Request::Spec spec{ .method = Net::HttpMethod::Delete,
                             .url = QUrl("https://api.minecraftservices.com/minecraft/profile/capes/active"),
                             .status = QCoreApplication::translate("CapeChange", "Removing cape") };
    if (!capeId.isEmpty()) {
        spec.method = Net::HttpMethod::Put;
        spec.data = QJsonDocument(QJsonObject{ { "capeId", capeId } }).toJson(QJsonDocument::Compact);
        spec.status = QCoreApplication::translate("CapeChange", "Equipping cape");
    }
    return profileRequest(token, std::move(spec));
}

SkinImportRequest::SkinImportRequest() : m_staging(std::make_unique<QTemporaryDir>())
{
    if (m_staging->isValid())
        m_path = m_staging->filePath("skin.png");
}

Result<SkinImportRequest> SkinImportRequest::fromUrl(const QString& input)
{
    const QUrl url(input.trimmed(), QUrl::StrictMode);
    if (!isSkinUrl(url))
        return std::unexpected(QCoreApplication::translate("SkinManageDialog", "Invalid url"));

    SkinImportRequest request;
    if (!request.m_staging->isValid())
        return std::unexpected(request.m_staging->errorString());
    auto job = makeShared<NetJob>(QCoreApplication::translate("SkinManageDialog", "Download skin"), APPLICATION->network());
    job->setAskRetry(false);
    // Keep redirects on the HTTP(S)-only Qt request path, independent of external downloaders.
    job->addNetAction(Net::Request::makeFile(url, request.m_path, Net::Request::Option::ForceQt));
    request.m_task = job;
    request.m_defaultName = url.fileName();
    return request;
}

Result<SkinImportRequest> SkinImportRequest::fromUsername(const QString& username)
{
    const auto user = username.trimmed();
    static const QRegularExpression validName(QStringLiteral(R"(\A[A-Za-z0-9_]{1,16}\z)"));
    if (!validName.match(user).hasMatch())
        return std::unexpected(QObject::tr("Invalid Minecraft username."));

    SkinImportRequest request;
    if (!request.m_staging->isValid())
        return std::unexpected(request.m_staging->errorString());
    auto download = Net::Request::makeFile(QUrl(), request.m_path, Net::Request::Option::ForceQt);
    const QString profileBase = QStringLiteral("https://sessionserver.mojang.com/session/minecraft/profile/");
    auto [profileRequest, profile] = Net::RPC::make<MinecraftProfile>({
        { .url = QUrl(profileBase) },
        [download](const QByteArray& bytes) -> Result<MinecraftProfile> {
            MinecraftProfile output;
            auto data = bytes;
            try {
                if (!Parsers::parseMinecraftProfileMojang(data, output) || output.skin.url.isEmpty())
                    return std::unexpected(QCoreApplication::translate("SkinManageDialog", "failed to parse get user profile response"));
            } catch (const Exception& error) {
                return std::unexpected(error.cause());
            }
            const QUrl texture(output.skin.url, QUrl::StrictMode);
            if (!isSkinUrl(texture))
                return std::unexpected(QCoreApplication::translate("SkinManageDialog", "Invalid url"));
            download->setUrl(texture);
            return output;
        }
    });
    const auto lookup = QUrl::fromEncoded("https://api.minecraftservices.com/minecraft/profile/lookup/name/" +
                                          QUrl::toPercentEncoding(user));
    auto uuidRequest = Net::RPC::make<QString>({
        { .url = lookup },
        [profileRequest, profileBase](const QByteArray& bytes) -> Result<QString> {
            const auto doc = QJsonDocument::fromJson(bytes);
            if (!doc.isObject())
                return std::unexpected(QCoreApplication::translate("SkinManageDialog", "failed to parse get user UUID response"));
            const auto id = doc.object().value("id").toString();
            if (id.isEmpty())
                return std::unexpected(QCoreApplication::translate("SkinManageDialog", "user id is empty"));
            static const QRegularExpression validId(QStringLiteral(R"(\A[0-9a-fA-F]{32}\z)"));
            if (!validId.match(id).hasMatch())
                return std::unexpected(QCoreApplication::translate("SkinManageDialog", "failed to parse get user UUID response"));
            profileRequest->setUrl(QUrl(profileBase + id));
            return id;
        }
    }).first;

    auto job = makeShared<SequentialTask>(QCoreApplication::translate("SkinManageDialog", "Download user skin"));
    job->addTask(uuidRequest);
    job->addTask(profileRequest);
    job->addTask(download);
    request.m_task = job;
    request.m_profile = profile;
    request.m_defaultName = user;
    return request;
}

Result<QString> SkinImportRequest::install(SkinList& list, const QString& name, const QStringList& availableCapes) const
{
    if (m_task && !m_task->wasSuccessful())
        return std::unexpected(m_task->failReason());
    QString installed;
    const auto error = list.installSkin(m_path, name.isEmpty() ? m_defaultName : name, &installed);
    if (!error.isEmpty())
        return std::unexpected(error);
    if (m_profile) {
        SkinModel skin(installed);
        skin.setModel(m_profile->skin.variant.toUpper() == "SLIM" ? SkinModel::SLIM : SkinModel::CLASSIC);
        skin.setURL(m_profile->skin.url);
        if (availableCapes.contains(m_profile->currentCape))
            skin.setCapeId(m_profile->currentCape);
        list.updateSkin(&skin);
    }
    return installed;
}
