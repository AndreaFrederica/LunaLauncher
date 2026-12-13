// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2023-2024 Trial97 <alexandru.tripon97@gmail.com>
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
#include "java/download/ManifestDownloadTask.h"

#include "Application.h"
#include "FileSystem.h"
#include "Json.h"
#include "minecraft/MirrorDownload.h"
#include "net/ChecksumValidator.h"
#include "net/NetJob.h"
#include "settings/SettingsObject.h"

struct File {
    QString path;
    QString url;
    QByteArray hash;
    bool isExec;
};

namespace Java {
ManifestDownloadTask::ManifestDownloadTask(QUrl url, QString final_path, QString checksumType, QString checksumHash)
    : m_url(url), m_final_path(final_path), m_checksum_type(checksumType), m_checksum_hash(checksumHash)
{}

void ManifestDownloadTask::executeTask()
{
    setStatus(tr("Downloading Java"));
    auto download = makeShared<NetJob>(QString("JRE::DownloadJava"), APPLICATION->network());

    // Rewrite the manifest URL through the shared mirror implementation.
    QUrl manifestUrl = m_url;
    const QUrl officialManifestUrl = manifestUrl;
    const auto mirror = MirrorDownload::resolve(APPLICATION->settings());
    const auto manifestUrls = MirrorDownload::downloadUrls(manifestUrl.toString(), mirror);
    manifestUrl = QUrl(manifestUrls.constFirst());

    auto [action, files] = Net::Request::makeByteArray(manifestUrl);
    MirrorDownload::configureFallbacks(action.get(), officialManifestUrl.toString(), mirror);
    if (!m_checksum_hash.isEmpty() && !m_checksum_type.isEmpty()) {
        auto hashType = QCryptographicHash::Algorithm::Sha1;
        if (m_checksum_type == "sha256") {
            hashType = QCryptographicHash::Algorithm::Sha256;
        }
        action->addValidator(new Net::ChecksumValidator(hashType, QByteArray::fromHex(m_checksum_hash.toUtf8())));
    }
    download->addNetAction(action);

    connect(download.get(), &Task::succeeded, this, [files, this] {
        if (!isRunning())
            return;
        const auto manifest = Json::requireObject(*files, "Java manifest");
        if (!manifest) {
            emitFailed(manifest.error());
            return;
        }
        const auto entries = Json::requireIsType<QJsonObject>(*manifest, "files", "Java manifest.files");
        if (!entries) {
            emitFailed(entries.error());
            return;
        }
        downloadJava(*entries);
    });
    startStage(download);
}

void ManifestDownloadTask::startStage(Task::Ptr stage)
{
    if (m_task)
        disconnect(m_task.get(), nullptr, this, nullptr);
    m_task = stage;
    connect(stage.get(), &Task::failed, this, &ManifestDownloadTask::emitFailed);
    connect(stage.get(), &Task::aborted, this, &ManifestDownloadTask::emitAborted);
    connect(stage.get(), &Task::progress, this, &ManifestDownloadTask::setProgress);
    connect(stage.get(), &Task::stepProgress, this, &ManifestDownloadTask::propagateStepProgress);
    connect(stage.get(), &Task::status, this, &ManifestDownloadTask::setStatus);
    connect(stage.get(), &Task::details, this, &ManifestDownloadTask::setDetails);
    stage->start();
}

void ManifestDownloadTask::downloadJava(const QJsonObject& list)
{
    // valid json doc, begin making jre spot
    FS::ensureFolderPathExists(m_final_path);
    std::vector<File> toDownload;
    for (auto it = list.constBegin(); it != list.constEnd(); ++it) {
        const auto file = FS::PathCombine(m_final_path, it.key());
        const auto meta = it.value().toObject();
        auto type = meta["type"].toString();
        if (type == "directory") {
            FS::ensureFolderPathExists(file);
        } else if (type == "link") {
            // this is *nix only !
            auto path = meta["target"].toString();
            if (!path.isEmpty()) {
                QFile::link(path, file);
            }
        } else if (type == "file") {
            // TODO download compressed version if it exists ?
            auto raw = meta["downloads"].toObject()["raw"].toObject();
            auto isExec = meta["executable"].toBool();
            auto url = raw["url"].toString();
            if (!url.isEmpty() && QUrl(url).isValid()) {
                auto f = File{ file, url, QByteArray::fromHex(raw["sha1"].toString().toLatin1()), isExec };
                toDownload.push_back(f);
            }
        }
    }
    auto elementDownload = makeShared<NetJob>("JRE::FileDownload", APPLICATION->network());

    // Resolve the mirror once and reuse it for every runtime file.
    const auto mirror = MirrorDownload::resolve(APPLICATION->settings());
    for (const auto& file : toDownload) {
        const QUrl officialDownloadUrl(file.url);
        const auto downloadUrls = MirrorDownload::downloadUrls(file.url, mirror);
        const QString downloadUrl = downloadUrls.constFirst();
        auto dl = Net::Request::makeFile(downloadUrl, file.path);
        MirrorDownload::configureFallbacks(dl.get(), officialDownloadUrl.toString(), mirror);
        if (!file.hash.isEmpty()) {
            dl->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha1, file.hash));
        }
        if (file.isExec) {
            connect(dl.get(), &Net::Request::succeeded, dl.get(),
                    [file] { QFile(file.path).setPermissions(QFile(file.path).permissions() | QFileDevice::Permissions(0x1111)); });
        }
        elementDownload->addNetAction(dl);
    }

    connect(elementDownload.get(), &Task::succeeded, this, &ManifestDownloadTask::emitSucceeded);
    startStage(elementDownload);
}

bool ManifestDownloadTask::abort()
{
    if (!isRunning())
        return false;
    const auto stage = m_task;
    return stage && stage->canAbort() && stage->abort();
}
}  // namespace Java
