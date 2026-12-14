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

#include "Nide8AuthDownloadTask.h"
#include <QCryptographicHash>
#include <QFile>

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include "Application.h"
#include "FileSystem.h"
#include "minecraft/auth/Nide8Auth.h"
#include "launch/LaunchTask.h"
#include "java/JavaVersion.h"

Nide8AuthDownloadTask::Nide8AuthDownloadTask(LaunchTask* parent, const QString& expectedHash)
    : LaunchStep(parent), m_expectedHash(expectedHash.trimmed().toLatin1().toLower())
{
    m_network.reset(new QNetworkAccessManager(this));
    m_jarPath = Nide8Auth::instance().getLocalPath();
}

bool Nide8AuthDownloadTask::abort()
{
    if (!canAbort() || !isRunning())
        return false;
    m_abortRequested = true;
    if (m_jarReply && m_jarReply->isRunning())
        m_jarReply->abort();
    if (!m_jarReply || !m_jarReply->isRunning())
        emitAborted();
    return true;
}

void Nide8AuthDownloadTask::executeTask()
{
    m_abortRequested = false;
    setStatus(tr("Checking nide8auth.jar..."));

    const JavaVersion javaVersion(m_parent->instance()->settings()->get("JavaVersion").toString());
    if (!javaVersion.major() || javaVersion.major() < 8 ||
        (javaVersion.major() == 8 && javaVersion.security() < 101)) {
        emitFailed(tr("UnifiedPass requires Java 8 update 101 or newer."));
        return;
    }

    if (!m_expectedHash.isEmpty() &&
        (m_expectedHash.size() != 40 || QByteArray::fromHex(m_expectedHash).toHex() != m_expectedHash)) {
        emitFailed(tr("UnifiedPass returned an invalid component SHA-1."));
        return;
    }
    {
        QFile cached(m_jarPath);
        QCryptographicHash hash(QCryptographicHash::Sha1);
        if (cached.open(QIODevice::ReadOnly) && cached.size() >= 50 * 1024) {
            if (m_expectedHash.isEmpty() || (hash.addData(&cached) && hash.result().toHex() == m_expectedHash)) {
                emitSucceeded();
                return;
            }
        }
    }

    // Need to download
    QString jarUrl = "https://login.mc-user.com:233/index/jar";

    QNetworkRequest request((QUrl(jarUrl)));
    request.setTransferTimeout(15000);
    request.setRawHeader("User-Agent", APPLICATION->getUserAgent().toUtf8());

    m_jarReply = m_network->get(request);
    connect(m_jarReply, &QNetworkReply::finished, this, &Nide8AuthDownloadTask::downloadJarFinished);
    connect(m_jarReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        m_totalSize = total;
        if (total > 0) {
            setProgress(received, total);
        }
        setDetails(tr("%1 / %2").arg(received / 1024).arg(total / 1024) + " KB");
    });
}

void Nide8AuthDownloadTask::downloadJarFinished()
{
    if (!m_jarReply)
        return;
    if (m_abortRequested) {
        m_jarReply->deleteLater();
        m_jarReply = nullptr;
        if (isRunning())
            emitAborted();
        return;
    }
    if (m_jarReply->error() != QNetworkReply::NoError) {
        emitFailed(tr("Failed to download nide8auth.jar: %1").arg(m_jarReply->errorString()));
        m_jarReply->deleteLater();
        m_jarReply = nullptr;
        return;
    }

    QByteArray jarData = m_jarReply->readAll();
    m_jarReply->deleteLater();
    m_jarReply = nullptr;

    if (jarData.size() < 50 * 1024 ||
        (!m_expectedHash.isEmpty() && QCryptographicHash::hash(jarData, QCryptographicHash::Sha1).toHex() != m_expectedHash)) {
        emitFailed(tr("The downloaded nide8auth.jar is invalid or does not match the server metadata."));
        return;
    }

    // Ensure parent directory exists
    QDir().mkpath(QFileInfo(m_jarPath).absolutePath());

    // Publish the complete artifact atomically so a partial response cannot
    // replace a previously valid cache.
    QSaveFile file(m_jarPath);
    if (!file.open(QIODevice::WriteOnly)) {
        emitFailed(tr("Failed to open nide8auth.jar for writing: %1").arg(file.errorString()));
        return;
    }
    if (file.write(jarData) != jarData.size() || !file.commit()) {
        emitFailed(tr("Failed to save nide8auth.jar: %1").arg(file.errorString()));
        return;
    }

    qDebug() << "Successfully downloaded nide8auth.jar to" << m_jarPath;
    emitSucceeded();
}
