// SPDX-License-Identifier: GPL-3.0-only
/*
 *  LunaLauncher - Minecraft Launcher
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

#include "net/LunaDownloadTask.h"
#include <QDir>
#include <QLocale>
#include "DownloadDiagnostics.h"
#include "minecraft/MirrorDownload.h"
#include <QJsonDocument>

#include <QCryptographicHash>
#include <QDateTime>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUuid>
#include <filesystem>

#include "Application.h"
#include "BuildConfig.h"
#include "FileSystem.h"
#include "StringUtils.h"
#include "net/ChecksumValidator.h"
#include "net/FileSink.h"
#include "net/Logging.h"
#include "net/MetaCacheSink.h"
#include "net/LunaDownloadLibrary.h"
#include "settings/SettingsObject.h"

namespace {
// 1 week in seconds — mirrors MetaCacheSink's private MAX_TIME_TO_EXPIRE.
constexpr qint64 kLunaDefaultCacheMaxAge = 1 * 7 * 24 * 60 * 60;


}  // namespace

#include <algorithm>

namespace Net {

LunaDownloadTask::LunaDownloadTask(QString path) : Request(), m_targetPath(std::move(path))
{
    logCat = taskDownloadLogC;
    m_resumeId = QUuid::createUuid().toString(QUuid::Id128);
    connect(&m_stallTimer, &QTimer::timeout, this, &LunaDownloadTask::checkStall);
}

LunaDownloadTask::~LunaDownloadTask()
{
    const auto partial = QFileInfo(m_targetPath).dir().filePath(m_resumeId + ".luna-part");
    QFile::remove(partial);
    QFile::remove(partial + ".map");
}

void LunaDownloadTask::prepareOutput()
{
    m_outputPath = m_targetPath;
    if (m_sink->hasValidators())
        m_outputPath += '.' + QUuid::createUuid().toString(QUuid::Id128) + ".lunapart";
}

void LunaDownloadTask::discardStagedOutput()
{
    if (!m_outputPath.isEmpty() && m_outputPath != m_targetPath) {
        QFile::remove(m_outputPath);
        m_outputPath.clear();
    }
}

QJsonObject LunaDownloadTask::fileDescriptor() const
{
    QJsonArray sources;
    for (const auto& url : orderedSources()) {
        QNetworkRequest request(url);
#if defined(LAUNCHER_APPLICATION)
        request.setHeader(QNetworkRequest::UserAgentHeader, APPLICATION->getUserAgent().toUtf8());
#else
        request.setHeader(QNetworkRequest::UserAgentHeader, BuildConfig.USER_AGENT.toUtf8());
#endif
        for (const auto& proxy : m_headerProxies)
            proxy->writeHeaders(request);
        QJsonObject headers;
        for (const auto& name : request.rawHeaderList())
            headers.insert(QString::fromLatin1(name), QString::fromUtf8(request.rawHeader(name)));
        sources.append(QJsonObject{ { "url", url.toString(QUrl::FullyEncoded) }, { "headers", headers } });
    }
    QJsonObject object{ { "sources", sources }, { "localPath", m_outputPath }, { "expectedSize", expectedSize() } };
    object.insert("resumeId", m_resumeId);
#if defined(LAUNCHER_APPLICATION)
    const auto settings = APPLICATION->settings();
    object.insert("skipProbe", settings->get("LunaDownloadSkipRangeProbe").toBool());
    object.insert("singleSmall", settings->get("LunaDownloadSingleSmallFiles").toBool());
    object.insert("slowTakeover", settings->get("LunaDownloadSlowTakeover").toBool());
    object.insert("slowKiB", qBound(1, settings->get("LunaDownloadSlowKiB").toInt(), 1024));
    object.insert("timeoutSeconds", settings->get("RequestTimeout").toInt());
    object.insert("diagnostics", DownloadDiagnostics::enabled());
    object.insert("language", QLocale::system().name().replace('_', '-') + ",en,*");
#endif
    if (!expectedHash().isEmpty())
        object.insert("hash", expectedHash());
    return object;
}

void LunaDownloadTask::recordSourceStatus(const QJsonObject& file)
{
    if (DownloadDiagnostics::enabled() && file.contains("timing"))
        DownloadDiagnostics::write(this, "timing", file.value("timing").toObject());
    const auto codes = file.value("sourceStatus").toArray();
    const auto urls = orderedSources();
    for (qsizetype i = 0; i < codes.size() && i < urls.size(); ++i) {
        const int code = codes.at(i).toInt();
        if (DownloadDiagnostics::enabled())
            DownloadDiagnostics::write(this, "source", {{"http", code}, {"source", DownloadDiagnostics::address(urls.at(i))}});
        if (code <= 0)
            continue;
        m_statusCode = code;
        if (urls.size() > 1) {
            if (code >= 400)
                MirrorDownload::reportFailure(urls.at(i).toString(), code);
            else if (code >= 200 && code < 300 && file.value("state").toInt() == 5)
                MirrorDownload::reportSuccess(urls.at(i).toString());
        }
    }
}

void LunaDownloadTask::recordNativeError(const QJsonObject& file)
{
    const auto error = file.value("error").toString().trimmed();
    if (!error.isEmpty())
        m_errorString = error;
}

void LunaDownloadTask::startBatchProxy()
{
    prepareOutput();
    m_batchProxy = true;
    m_recovery = m_recoveryQt = false;
    m_sourceOffset = 0;
    recordTransfer(".NET", "batch", 0);
    DownloadDiagnostics::begin(this, ".NET");
    m_finished = false;
    m_error = QNetworkReply::NoError;
    m_errorString.clear();
    m_statusCode = -1;
    setProgress(0, -1);
    start();
}

bool LunaDownloadTask::finishBatchProxy()
{
    if (!m_batchProxy || m_finished)
        return wasSuccessful();
    if (m_abortRequested) {
        failBatchProxy(tr("Download aborted"));
        return false;
    }
    m_finished = true;
    m_batchProxy = false;
    finishDownload();
    return wasSuccessful();
}

void LunaDownloadTask::recoverBatchFile(bool useQt, int sourceOffset)
{
    m_batchProxy = false;
    m_recovery = true;
    m_recoveryQt = useQt;
    m_sourceOffset = sourceOffset;
    discardStagedOutput();
    if (isRunning())
        executeTask();
    else
        start();
}

QList<QUrl> LunaDownloadTask::orderedSources() const
{
    auto urls = downloadUrls();
    if (urls.size() > 1)
        std::rotate(urls.begin(), urls.begin() + m_sourceOffset % urls.size(), urls.end());
    return urls;
}

void LunaDownloadTask::failBatchProxy(const QString& reason)
{
    if (!m_batchProxy || m_finished)
        return;
    m_finished = true;
    m_batchProxy = false;
    discardStagedOutput();
    failOrAbort(reason);
}

bool LunaDownloadTask::shouldUseFor(const QUrl& url)
{
    if (!APPLICATION_DYN || !BuildConfig.LUNA_DOWNLOAD_ENABLED) {
        return false;
    }
    if (APPLICATION->settings()->get("DownloadBackend").toInt() != 2) {
        return false;
    }
    return url.scheme() == "http" || url.scheme() == "https";
}

Request::Ptr LunaDownloadTask::makeFile(QUrl url, QString path, Options options)
{
    auto dl = makeShared<LunaDownloadTask>(path);
    dl->m_url = std::move(url);
    dl->setObjectName(QString("LUNA_FILE:") + dl->m_url.toString());
    dl->initializeOptions(options);
    dl->m_sink.reset(new FileSink(path));
    return dl;
}

Request::Ptr LunaDownloadTask::makeCached(QUrl url, MetaEntryPtr entry, Options options)
{
    auto dl = makeShared<LunaDownloadTask>(entry->getFullPath());
    dl->m_url = std::move(url);
    dl->setObjectName(QString("LUNA_CACHE:") + dl->m_url.toString());
    dl->initializeOptions(options);
    dl->m_cacheEntry = entry;
    dl->m_isEternal = options.testFlag(Option::MakeEternal);
    auto md5Node = new ChecksumValidator(QCryptographicHash::Md5);
    dl->m_sink.reset(new MetaCacheSink(entry, md5Node, dl->m_isEternal));
    return dl;
}

void LunaDownloadTask::executeTask()
{
    if (m_batchProxy)
        return;
    // NetJob retries a failed action by restarting the very same task object, so
    // every attempt has to start from a clean slate. Without this reset a retry
    // would ignore all native events (m_finished) and hang forever.
    m_finished = false;
    m_usingLuna = false;
    m_stalled = false;
    m_taskId = -1;
    m_statusCode = -1;
    m_error = QNetworkReply::NoError;
    m_errorString.clear();

    if (m_recoveryQt) {
        startQtFallback(tr("Native retries exhausted"), ".NET-batch");
        return;
    }
    if (!m_recovery && !shouldUseFor(m_url)) {
        Request::executeTask();
        return;
    }

    setStatus(tr("Requesting %1").arg(StringUtils::truncateUrlHumanFriendly(m_url, 80)));

    if (!isRunning() || m_abortRequested) {
        return;
    }

    if (!FS::ensureFilePathExists(m_targetPath)) {
        emitFailed(tr("Could not create folder for %1").arg(m_targetPath));
        return;
    }

    auto& lib = LunaDownloadLibrary::instance();
    if (!lib.load()) {
        startQtFallback(lib.errorString(), ".NET-load");
        return;
    }
    auto* bridge = lib.bridge();
    if (!bridge) {
        startQtFallback(tr("Luna.Download event bridge is unavailable"), ".NET-bridge");
        return;
    }

    // Connect before starting so no event is missed. Events are queued to the
    // main thread, so m_taskId is always assigned before any handler runs.
    connect(bridge, &LunaDownloadBridge::taskEvent, this, &LunaDownloadTask::onTaskEvent, Qt::UniqueConnection);

    prepareOutput();
    m_taskId = lib.startDownload(QJsonArray{ fileDescriptor() });
    if (m_taskId < 0) {
        startQtFallback(tr("Luna.Download failed to start the download"), ".NET-start");
        return;
    }

    m_usingLuna = true;
    recordTransfer(".NET", "file", 0);
    DownloadDiagnostics::begin(this, ".NET");
    startStallWatch();
    setStatus(tr("Downloading with Luna.Download: %1").arg(StringUtils::truncateUrlHumanFriendly(m_url, 80)));

    // Safety net: handle a terminal state that might have been reached before
    // the connection was fully set up (should not happen in practice).
    const int state = lib.taskState(m_taskId);
    if (state == 1 || state == 2 || state == 3) {
        onTaskEvent(m_taskId, state, 0, -1, 0, 0);
    }
}

void LunaDownloadTask::onTaskEvent(int taskId, int eventType, qint64 downloaded, qint64 total, qint64 speed, int threads)
{
    if (m_finished || taskId != m_taskId) {
        return;
    }

    auto& lib = LunaDownloadLibrary::instance();
    recordTransfer(".NET", "file", eventType == static_cast<int>(LunaDownloadEvent::Progress) ? qMax(0, threads) : 0);

    if (!m_abortRequested && eventType != static_cast<int>(LunaDownloadEvent::Progress)) {
        const auto files = QJsonDocument::fromJson(lib.taskProgressDetailJson(taskId)).object().value("files").toArray();
        if (!files.isEmpty())
            recordSourceStatus(files.first().toObject());
    }
    switch (static_cast<LunaDownloadEvent>(eventType)) {
        case LunaDownloadEvent::Progress: {
            // Only a change in the number of received bytes counts as progress:
            // the native library keeps pushing samples even when a chunk is wedged.
            if (downloaded != m_lastKnownBytes) {
                m_lastKnownBytes = downloaded;
                m_stallClock.restart();
            }
            if (total > 0 && downloaded > 0) {
                const auto files = QJsonDocument::fromJson(lib.taskProgressDetailJson(taskId)).object().value("files").toArray();
                if (!files.isEmpty()) {
                    auto info = property("transfer").toJsonObject();
                    info.insert("segments", files.first().toObject().value("segments"));
                    setProperty("transfer", info);
                }
            }
            setTransferRate(speed);
            if (total > 0) {
                setProgress(downloaded, total);
            }
            const QString progress = tr("%1 / %2")
                                         .arg(StringUtils::humanReadableFileSize(downloaded))
                                         .arg(total > 0 ? StringUtils::humanReadableFileSize(total) : tr("unknown"));
            const QString speedText = tr("%1 /s").arg(StringUtils::humanReadableFileSize(speed));
            setDetails(progress + "\n" + speedText);
            break;
        }
        case LunaDownloadEvent::Finished: {
            stopStallWatch();
            m_finished = true;
            lib.releaseTask(m_taskId);
            if (m_abortRequested) {
                discardStagedOutput();
                emitAborted();
                return;
            }
            finishDownload();
            break;
        }
        case LunaDownloadEvent::Failed:
        case LunaDownloadEvent::Aborted: {
            stopStallWatch();
            m_finished = true;
            const QString error = lib.taskErrorString(m_taskId);
            lib.releaseTask(m_taskId);
            discardStagedOutput();
            if (m_stalled && !m_abortRequested) {
                m_usingLuna = false;
                startQtFallback(m_errorString, ".NET-stall");
            } else {
                failOrAbort(error);
            }
            break;
        }
    }
}

void LunaDownloadTask::finishDownload()
{
    QFileInfo targetInfo(m_outputPath);
    if (!targetInfo.exists() || !targetInfo.isFile()) {
        m_error = QNetworkReply::UnknownContentError;
        m_errorString = tr("Luna.Download finished but produced no file: %1").arg(m_targetPath);
        emitFailed(m_errorString);
        return;
    }

    m_statusCode = 200;

    if (m_sink->hasValidators()) {
        QFile input(m_outputPath);
        if (!input.open(QIODevice::ReadOnly)) {
            m_error = QNetworkReply::ContentAccessDenied;
            m_errorString = tr("Could not open Luna.Download output file %1: %2").arg(m_targetPath, input.errorString());
            discardStagedOutput();
            emitFailed(m_errorString);
            return;
        }

        const auto result = m_sink->validateExternalData(input);
        input.close();
        if (!result) {
            discardStagedOutput();
            m_error = QNetworkReply::UnknownContentError;
            m_errorString = tr("Luna.Download output validation failed for %1: %2").arg(m_targetPath, result.error());
            emitFailed(m_errorString);
            return;
        }
    }

    if (m_outputPath != m_targetPath) {
        std::error_code error;
        std::filesystem::rename(targetInfo.filesystemFilePath(), QFileInfo(m_targetPath).filesystemFilePath(), error);
        if (error) {
            discardStagedOutput();
            m_error = QNetworkReply::ContentAccessDenied;
            m_errorString = tr("Could not replace %1: %2").arg(m_targetPath, QString::fromStdString(error.message()));
            emitFailed(m_errorString);
            return;
        }
        m_outputPath.clear();
        targetInfo.setFile(m_targetPath);
    }

    // For the cached (MetaCacheSink) case only: update the cache metadata manually,
    // clearing HTTP validators that belonged to the previous file.
    if (m_cacheEntry) {
        m_cacheEntry->setETag({});
        m_cacheEntry->setRemoteChangedTimestamp({});
        if (auto* cacheSink = dynamic_cast<MetaCacheSink*>(m_sink.get())) {
            m_cacheEntry->setMD5Sum(QString::fromLatin1(cacheSink->md5Sum().toHex()));
        }
        m_cacheEntry->setLocalChangedTimestamp(targetInfo.lastModified().toUTC().toMSecsSinceEpoch());
        if (m_isEternal) {
            m_cacheEntry->makeEternal(true);
        } else {
            m_cacheEntry->setMaximumAge(kLunaDefaultCacheMaxAge);
        }
        m_cacheEntry->setCurrentAge(0);
        m_cacheEntry->setLastRefresh(QDateTime::currentSecsSinceEpoch());
        m_cacheEntry->setStale(false);
        APPLICATION->metacache()->updateEntry(m_cacheEntry);
    }

    setProgress(targetInfo.size(), targetInfo.size());
    emitSucceeded();
}

void LunaDownloadTask::failOrAbort(const QString& reason)
{
    if (m_abortRequested) {
        m_error = QNetworkReply::OperationCanceledError;
        m_errorString = tr("Download aborted");
        emitAborted();
        return;
    }
    m_error = QNetworkReply::UnknownNetworkError;
    m_errorString = m_statusCode >= 400 ? tr("HTTP %1").arg(m_statusCode) :
                    reason.isEmpty() ? tr("Luna.Download failed for %1").arg(m_url.toString()) : reason;
    emitFailed(m_errorString);
}

void LunaDownloadTask::startQtFallback(const QString& reason, const QString& route)
{
    if ((m_recovery && !m_recoveryQt) || !APPLICATION->settings()->get("LunaDownloadFallbackToQt").toBool()) {
        m_error = QNetworkReply::UnknownNetworkError;
        m_errorString = reason;
        emitFailed(reason);
        return;
    }
    m_fallbackRoute = route;
    qCWarning(taskDownloadLogC) << getUid().toString() << "Falling back to Qt" << route;
    Request::executeTask();
}

bool LunaDownloadTask::abort()
{
    if (!isRunning() || m_abortRequested)
        return true;
    stopStallWatch();
    if (m_batchProxy) {
        m_abortRequested = true;
        return true;
    }
    if (!m_usingLuna) {
        return Request::abort();
    }
    m_abortRequested = true;
    if (m_taskId >= 0 && !m_finished) {
        LunaDownloadLibrary::instance().abortDownload(m_taskId);
    }
    return true;
}

void LunaDownloadTask::startStallWatch()
{
    stopStallWatch();

    int timeoutSeconds = 60;
#if defined(LAUNCHER_APPLICATION)
    if (APPLICATION_DYN)
        timeoutSeconds = APPLICATION->settings()->get("RequestTimeout").toInt();
#endif

    // Same semantics as QNetworkRequest::setTransferTimeout(0): timeout disabled.
    if (timeoutSeconds <= 0)
        return;

    m_stallTimeoutMs = qMax(5, timeoutSeconds) * 1000;
    m_lastKnownBytes = 0;
    m_stallClock.start();
    m_stallTimer.start(qBound(1000, m_stallTimeoutMs / 4, 5000));
}

void LunaDownloadTask::stopStallWatch()
{
    m_stallTimer.stop();
}

void LunaDownloadTask::checkStall()
{
    if (m_finished || !m_usingLuna || m_stallTimeoutMs <= 0) {
        stopStallWatch();
        return;
    }
    if (m_stallClock.elapsed() < m_stallTimeoutMs)
        return;
    handleStall();
}

void LunaDownloadTask::handleStall()
{
    stopStallWatch();

    const int stalledTask = m_taskId;
    const int seconds = m_stallTimeoutMs / 1000;
    const QString reason = tr("Luna.Download received no data for %1 s").arg(seconds);
    qCWarning(taskDownloadLogC) << getUid().toString() << reason;

    // The terminal callback owns release and fallback, after native writes stop.
    m_stalled = true;
    m_error = QNetworkReply::TimeoutError;
    m_errorString = reason;

    if (stalledTask >= 0)
        LunaDownloadLibrary::instance().abortDownload(stalledTask);
}

}  // namespace Net
