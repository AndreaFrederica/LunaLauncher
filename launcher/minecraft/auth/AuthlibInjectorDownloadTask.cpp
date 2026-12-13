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

#include "AuthlibInjectorDownloadTask.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include "Application.h"
#include "FileSystem.h"
#include "minecraft/MirrorDownload.h"
#include "minecraft/auth/AuthlibInjector.h"

AuthlibInjectorDownloadTask::AuthlibInjectorDownloadTask(LaunchTask* parent) : LaunchStep(parent)
{
    m_network.reset(new QNetworkAccessManager(this));
    m_jarPath = AuthlibInjector::instance().getLocalPath();
    m_metadataPath = AuthlibInjector::instance().getMetadataPath();
}

bool AuthlibInjectorDownloadTask::abort()
{
    if (!canAbort() || !isRunning())
        return false;
    m_abortRequested = true;
    if (m_infoReply && m_infoReply->isRunning())
        m_infoReply->abort();
    if (m_jarReply && m_jarReply->isRunning())
        m_jarReply->abort();
    if ((!m_infoReply || !m_infoReply->isRunning()) && (!m_jarReply || !m_jarReply->isRunning()))
        emitAborted();
    return true;
}

void AuthlibInjectorDownloadTask::executeTask()
{
    m_abortRequested = false;
    m_triedOfficial = false;
    setStatus(tr("Checking authlib-injector version..."));

    // Check if we already have a valid cached version
    QFileInfo fileInfo(m_jarPath);
    if (fileInfo.exists() && fileInfo.size() > 100 * 1024) {
        // File exists and is larger than 100KB, consider it valid
        emitSucceeded();
        return;
    }

    // Prefer the selected mirror; the official source is still the fallback below.
    const auto mirror = MirrorDownload::resolve(APPLICATION->settings());
    QString infoUrl = mirror.authlibInjectorBase.isEmpty()
                          ? QStringLiteral("https://authlib-injector.yushi.moe/artifact/latest.json")
                          : mirror.authlibInjectorBase + QStringLiteral("artifact/latest.json");

    const auto officialInfoUrl = QStringLiteral("https://authlib-injector.yushi.moe/artifact/latest.json");
    m_triedOfficial = infoUrl == officialInfoUrl;
    QNetworkRequest request((QUrl(infoUrl)));
    request.setTransferTimeout(15000);
    request.setRawHeader("User-Agent", APPLICATION->getUserAgent().toUtf8());

    m_infoReply = m_network->get(request);
    connect(m_infoReply, &QNetworkReply::finished, this, &AuthlibInjectorDownloadTask::downloadInfoFinished);
    connect(m_infoReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (total > 0) {
            setProgress(received, total);
        }
    });
}

void AuthlibInjectorDownloadTask::downloadInfoFinished()
{
    if (m_abortRequested) {
        m_infoReply->deleteLater();
        m_infoReply = nullptr;
        if (isRunning())
            emitAborted();
        return;
    }
    if (m_infoReply->error() != QNetworkReply::NoError) {
        if (m_triedOfficial) {
            const auto reason = m_infoReply->errorString();
            m_infoReply->deleteLater();
            m_infoReply = nullptr;
            emitFailed(tr("Could not download authlib-injector metadata: %1").arg(reason));
            return;
        }
        m_triedOfficial = true;
        qWarning() << "Failed to fetch authlib-injector info from BMCLAPI:" << m_infoReply->errorString();
        // Try official source
        QString infoUrl = "https://authlib-injector.yushi.moe/artifact/latest.json";
        QNetworkRequest request((QUrl(infoUrl)));
        request.setTransferTimeout(15000);
        request.setRawHeader("User-Agent", APPLICATION->getUserAgent().toUtf8());

        m_infoReply->deleteLater();
        m_infoReply = m_network->get(request);
        connect(m_infoReply, &QNetworkReply::finished, this, &AuthlibInjectorDownloadTask::downloadInfoFinished);
        connect(m_infoReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
            if (total > 0) {
                setProgress(received, total);
            }
        });
        return;
    }

    QByteArray data = m_infoReply->readAll();
    m_infoReply->deleteLater();
    m_infoReply = nullptr;

    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        emitFailed(tr("Failed to parse authlib-injector info: %1").arg(parseError.errorString()));
        return;
    }

    QJsonObject obj = doc.object();
    QString jarDownloadUrl = obj["download_url"].toString();
    QString checksum = obj["checksums"].toObject()["sha256"].toString();
    m_version = obj["version"].toString();
    m_metadataObj = obj;  // Save full metadata for later

    if (jarDownloadUrl.isEmpty()) {
        emitFailed(tr("authlib-injector info missing download_url"));
        return;
    }

    startJarDownload(jarDownloadUrl, checksum);
}

void AuthlibInjectorDownloadTask::startJarDownload(const QString& url, const QString& checksum)
{
    static const QRegularExpression sha256("^[0-9a-fA-F]{64}$");
    if (QUrl(url).scheme() != "https" || !sha256.match(checksum).hasMatch()) {
        emitFailed(tr("authlib-injector metadata must provide an HTTPS download and a SHA-256 checksum."));
        return;
    }
    setStatus(tr("Downloading authlib-injector..."));

    // Ensure parent directory exists
    QDir().mkpath(QFileInfo(m_jarPath).absolutePath());

    QNetworkRequest request((QUrl(url)));
    request.setTransferTimeout(15000);
    request.setRawHeader("User-Agent", APPLICATION->getUserAgent().toUtf8());

    m_jarReply = m_network->get(request);
    connect(m_jarReply, &QNetworkReply::finished, this, &AuthlibInjectorDownloadTask::downloadJarFinished);
    connect(m_jarReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        m_totalSize = total;
        m_downloadedSize = received;
        if (total > 0) {
            setProgress(received, total);
        }
        setDetails(tr("%1 / %2").arg(received / 1024).arg(total / 1024) + " KB");
    });

    m_expectedChecksum = checksum;
}

void AuthlibInjectorDownloadTask::downloadJarFinished()
{
    if (m_abortRequested) {
        m_jarReply->deleteLater();
        m_jarReply = nullptr;
        if (isRunning())
            emitAborted();
        return;
    }
    if (m_jarReply->error() != QNetworkReply::NoError) {
        emitFailed(tr("Failed to download authlib-injector: %1").arg(m_jarReply->errorString()));
        m_jarReply->deleteLater();
        m_jarReply = nullptr;
        return;
    }

    QByteArray jarData = m_jarReply->readAll();
    m_jarReply->deleteLater();
    m_jarReply = nullptr;

    const auto hash = QCryptographicHash::hash(jarData, QCryptographicHash::Sha256).toHex();
    if (hash != m_expectedChecksum.toLatin1().toLower() || jarData.size() < 100 * 1024) {
        emitFailed(tr("authlib-injector download failed integrity verification."));
        return;
    }

    // Write to file
    QSaveFile file(m_jarPath);
    if (!file.open(QIODevice::WriteOnly)) {
        emitFailed(tr("Failed to open authlib-injector.jar for writing: %1").arg(file.errorString()));
        return;
    }

    if (file.write(jarData) != jarData.size() || !file.commit()) {
        emitFailed(tr("Could not save authlib-injector: %1").arg(file.errorString()));
        return;
    }

    // Save metadata (version info)
    if (!m_version.isEmpty()) {
        QJsonDocument metadataDoc(m_metadataObj);
        QFile metadataFile(m_metadataPath);
        if (metadataFile.open(QIODevice::WriteOnly)) {
            metadataFile.write(metadataDoc.toJson());
            metadataFile.close();
            qDebug() << "Saved authlib-injector metadata: version" << m_version;
        } else {
            qWarning() << "Failed to save authlib-injector metadata";
        }
    }

    qDebug() << "Successfully downloaded authlib-injector to" << m_jarPath;
    emitSucceeded();
}
