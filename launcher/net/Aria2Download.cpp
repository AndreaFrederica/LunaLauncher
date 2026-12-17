// SPDX-License-Identifier: GPL-3.0-only

#include "net/Aria2Download.h"
#include "DownloadDiagnostics.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QNetworkRequest>
#include <QUuid>
#include <filesystem>

#include "Application.h"
#include "BuildConfig.h"
#include "FileSystem.h"
#include "MMCTime.h"
#include "StringUtils.h"
#include "net/FileSink.h"
#include "net/Logging.h"
#include "net/MetaCacheSink.h"
#include "settings/SettingsObject.h"

namespace {
// 1 week in seconds — mirrors MetaCacheSink's private MAX_TIME_TO_EXPIRE.
constexpr qint64 kAria2DefaultCacheMaxAge = 1 * 7 * 24 * 60 * 60;
}  // namespace

namespace Net {

Aria2Download::Aria2Download(QString path) : Request(), m_targetPath(std::move(path))
{
    logCat = taskDownloadLogC;
    connect(&m_stallTimer, &QTimer::timeout, this, &Aria2Download::checkStall);
}

bool Aria2Download::shouldUseFor(const QUrl& url)
{
    if (!APPLICATION_DYN || !Aria2Manager::instance()->isEnabledBySettings()) {
        return false;
    }
    return url.scheme() == "http" || url.scheme() == "https";
}

Request::Ptr Aria2Download::makeFile(QUrl url, QString path, Options options)
{
    auto dl = makeShared<Aria2Download>(path);
    dl->m_url = std::move(url);
    dl->setObjectName(QString("ARIA2_FILE:") + dl->m_url.toString());
    dl->initializeOptions(options);
    dl->m_sink.reset(new FileSink(path));
    return dl;
}

Request::Ptr Aria2Download::makeCached(QUrl url, MetaEntryPtr entry, Options options)
{
    auto dl = makeShared<Aria2Download>(entry->getFullPath());
    dl->m_url = std::move(url);
    dl->setObjectName(QString("ARIA2_CACHE:") + dl->m_url.toString());
    dl->initializeOptions(options);
    dl->m_cacheEntry = entry;
    dl->m_isEternal = options.testFlag(Option::MakeEternal);
    auto md5Node = new ChecksumValidator(QCryptographicHash::Md5);
    dl->m_sink.reset(new MetaCacheSink(entry, md5Node, dl->m_isEternal));
    return dl;
}

void Aria2Download::executeTask()
{
    // NetJob restarts failed actions on the same object, so each attempt has to
    // start from a clean slate instead of inheriting m_finished from the last one.
    m_finished = false;
    ++m_attempt;
    m_tempPath.clear();
    m_statusCode = -1;
    m_error = QNetworkReply::NoError;
    m_errorString.clear();
    m_gid.clear();
    m_fallbackPending = false;

    if (!shouldUseFor(m_url)) {
        Request::executeTask();
        return;
    }

    setStatus(tr("Requesting %1").arg(StringUtils::truncateUrlHumanFriendly(m_url, 80)));

    if (!isRunning() || m_abortRequested) {
        return;
    }

    QNetworkRequest request(m_url);
#if defined(LAUNCHER_APPLICATION)
    auto userAgent = APPLICATION->getUserAgent();
#else
    auto userAgent = BuildConfig.USER_AGENT;
#endif
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent.toUtf8());
    for (auto& headerProxy : m_headerProxies) {
        headerProxy->writeHeaders(request);
    }

    QString error;
    auto manager = Aria2Manager::instance();
    if (!manager->ensureStarted(&error)) {
        startQtFallback(error, "aria2-start");
        return;
    }

    QFileInfo targetInfo(m_targetPath);
    if (!FS::ensureFilePathExists(m_targetPath)) {
        emitFailed(tr("Could not create folder for %1").arg(m_targetPath));
        return;
    }

    // A lost RPC response must never leave a writer sharing the next attempt's path.
    m_tempPath = targetInfo.absoluteFilePath() + '.' + QUuid::createUuid().toString(QUuid::Id128) + ".aria2part";
    QFileInfo tempInfo(m_tempPath);
    auto options = buildAria2Options(request);

    connect(manager, &Aria2Manager::downloadChanged, this, &Aria2Download::aria2DownloadChanged, Qt::UniqueConnection);
    connect(manager, &Aria2Manager::downloadGidChanged, this, &Aria2Download::aria2DownloadGidChanged, Qt::UniqueConnection);
    m_adding = true;
    manager->addDownload(m_url, tempInfo.absolutePath(), tempInfo.fileName(), options, this,
                         [this, attempt = m_attempt](bool ok, const QString& gid, const QString& error) {
                             if (attempt != m_attempt) {
                                 if (ok) Aria2Manager::instance()->removeDownload(gid);
                                 return;
                             }
                             m_adding = false;
                             if (!ok) {
                                 if (m_abortRequested) {
                                     emitAborted();
                                     return;
                                 }
                                 startQtFallback(error, "aria2-submit");
                                 return;
                             }
                             m_gid = gid;
                             if (m_abortRequested || getState() == Task::State::AbortedByUser) {
                                 Aria2Manager::instance()->removeDownload(gid);
                                 return;
                             }
                             recordTransfer("aria2", "file");
                             DownloadDiagnostics::begin(this, "aria2");
                             startStallWatch();
                             setStatus(tr("Downloading with aria2: %1").arg(StringUtils::truncateUrlHumanFriendly(m_url, 80)));
                         });
}

QJsonObject Aria2Download::buildAria2Options(QNetworkRequest& request) const
{
    QJsonObject options;
    QJsonArray headers;
    for (const auto& header : request.rawHeaderList()) {
        headers.append(QString::fromUtf8(header + ": " + request.rawHeader(header)));
    }
    if (!headers.isEmpty()) {
        options.insert("header", headers);
    }

    const auto userAgent = request.header(QNetworkRequest::UserAgentHeader).toByteArray();
    if (!userAgent.isEmpty()) {
        options.insert("user-agent", QString::fromUtf8(userAgent));
    }
    return options;
}

void Aria2Download::startQtFallback(const QString& reason, const QString& route)
{
    if (!Aria2Manager::instance()->fallbackToQtEnabled()) {
        m_error = QNetworkReply::UnknownNetworkError;
        m_errorString = reason;
        emitFailed(reason);
        return;
    }
    m_fallbackRoute = route;
    qCWarning(taskDownloadLogC) << getUid().toString() << "Falling back to Qt" << route;
    Request::executeTask();
}

void Aria2Download::aria2DownloadChanged(const QString& gid, const Aria2DownloadInfo& info)
{
    if (gid.isEmpty() || gid != m_gid || m_finished) {
        return;
    }

    // Only newly transferred bytes count as progress: aria2 keeps reporting
    // status samples even while every connection is stalled.
    if (info.completedLength != m_lastKnownBytes) {
        m_lastKnownBytes = info.completedLength;
        m_stallClock.restart();
    }

    setProgress(info.completedLength, info.totalLength);
    setTransferRate(info.downloadSpeed);
    QString progress = tr("%1 / %2")
                           .arg(StringUtils::humanReadableFileSize(info.completedLength))
                           .arg(info.totalLength > 0 ? StringUtils::humanReadableFileSize(info.totalLength) : tr("unknown"));
    QString speed = tr("%1 /s").arg(StringUtils::humanReadableFileSize(info.downloadSpeed));
    setDetails(progress + "\n" + speed);

    if (info.status == "complete") {
        stopStallWatch();
        m_gid.clear();
        if (m_abortRequested || m_state == State::AbortedByUser) {
            m_finished = true;
            m_sink->abort();
            discardOutput();
            emitAborted();
            return;
        }
        m_finished = true;
        m_statusCode = 200;
        finishFromTempFile();
    } else if (info.status == "error" || info.status == "removed") {
        stopStallWatch();
        m_finished = true;
        if (!m_fallbackPending) {
            m_error = info.status == "removed" ? QNetworkReply::OperationCanceledError : QNetworkReply::UnknownNetworkError;
            m_errorString = info.errorMessage.isEmpty() ? tr("aria2 download failed with status %1").arg(info.status) : info.errorMessage;
        }
        m_sink->abort();
        discardOutput();
        const bool wasAborted = m_abortRequested || m_state == State::AbortedByUser;
        const bool shouldFallback = m_fallbackPending && !wasAborted;
        const auto fallbackReason = m_errorString;
        m_fallbackPending = false;
        m_gid.clear();
        if (wasAborted) {
            emitAborted();
        } else if (shouldFallback) {
            startQtFallback(fallbackReason, "aria2-stall");
        } else {
            if (tryNextFallback()) return;
            emitFailed(m_errorString);
        }
    }
}

void Aria2Download::aria2DownloadGidChanged(const QString& oldGid, const QString& newGid, const Aria2DownloadInfo& info)
{
    if (oldGid != m_gid || m_finished) {
        return;
    }
    m_gid = newGid;
    if (m_abortRequested || m_fallbackPending) {
        Aria2Manager::instance()->removeDownload(newGid);
        return;
    }
    aria2DownloadChanged(newGid, info);
}

void Aria2Download::discardOutput()
{
    if (m_tempPath.isEmpty()) return;
    QFile::remove(m_tempPath + ".aria2");
    QFile::remove(m_tempPath);
    m_tempPath.clear();
}

void Aria2Download::finishFromTempFile()
{
    if (!QFileInfo(m_tempPath).isFile()) {
        m_error = QNetworkReply::UnknownContentError;
        m_errorString = tr("aria2 finished but produced no file: %1").arg(m_targetPath);
        discardOutput();
        if (!tryNextFallback()) emitFailed(m_errorString);
        return;
    }
    QByteArray md5;
    if (m_sink->hasValidators()) {
        QFile input(m_tempPath);
        if (!input.open(QIODevice::ReadOnly)) {
            m_error = QNetworkReply::ContentAccessDenied;
            m_errorString = tr("Could not open aria2 output file %1: %2").arg(m_tempPath, input.errorString());
            discardOutput();
            emitFailed(m_errorString);
            return;
        }
        const auto attempt = m_attempt;
        const auto valid = m_sink->validateExternalData(input);
        input.close();
        if (attempt != m_attempt || !isRunning() || m_abortRequested)
            return;
        if (!valid) {
            m_error = QNetworkReply::UnknownContentError;
            m_errorString = tr("aria2 output validation failed for %1: %2").arg(m_targetPath, valid.error());
            discardOutput();
            if (!tryNextFallback()) emitFailed(m_errorString);
            return;
        }
        if (auto* cache = dynamic_cast<MetaCacheSink*>(m_sink.get()))
            md5 = cache->md5Sum();
    }
    commitVerifiedFile(md5, 4);
}

void Aria2Download::commitVerifiedFile(const QByteArray& md5, int retries)
{
    if (!isRunning() || m_abortRequested) return;
    // Same directory: never fall back to copying over a known-good target.
    std::error_code error;
    std::filesystem::rename(QFileInfo(m_tempPath).filesystemFilePath(), QFileInfo(m_targetPath).filesystemFilePath(), error);
    if (error && retries > 0) {
        QTimer::singleShot(100, this, [this, attempt = m_attempt, md5, retries] {
            if (attempt == m_attempt) commitVerifiedFile(md5, retries - 1);
        });
        return;
    }
    if (error) {
        m_error = QNetworkReply::UnknownContentError;
        m_errorString = tr("Could not move aria2 output file from %1 to %2").arg(m_tempPath, m_targetPath);
        discardOutput();
        emitFailed(m_errorString);
        return;
    }
    QFile::remove(m_tempPath + ".aria2");
    m_tempPath.clear();

    // For the cached (MetaCacheSink) case only: update the cache metadata
    // manually. Old HTTP validators describe the previous file, not this download.
    if (m_cacheEntry) {
        m_cacheEntry->setETag({});
        m_cacheEntry->setRemoteChangedTimestamp({});
        QFileInfo targetInfo(m_targetPath);
        m_cacheEntry->setMD5Sum(QString::fromLatin1(md5.toHex()));
        m_cacheEntry->setLocalChangedTimestamp(targetInfo.lastModified().toUTC().toMSecsSinceEpoch());
        if (m_isEternal) {
            m_cacheEntry->makeEternal(true);
        } else {
            m_cacheEntry->setMaximumAge(kAria2DefaultCacheMaxAge);
        }
        m_cacheEntry->setCurrentAge(0);
        m_cacheEntry->setLastRefresh(QDateTime::currentSecsSinceEpoch());
        m_cacheEntry->setStale(false);
        APPLICATION->metacache()->updateEntry(m_cacheEntry);
    }

    emitSucceeded();
}

bool Aria2Download::abort()
{
    if (m_usingQt)
        return Request::abort();
    if (!isRunning() || m_abortRequested)
        return true;
    stopStallWatch();
    if (m_adding) {
        m_abortRequested = true;
        return true;
    }
    if (!m_gid.isEmpty()) {
        m_abortRequested = true;
        Aria2Manager::instance()->removeDownload(m_gid);
        return true;
    }
    m_finished = true;
    discardOutput();
    return Request::abort();
}

void Aria2Download::startStallWatch()
{
    stopStallWatch();

    int timeoutSeconds = 60;
#if defined(LAUNCHER_APPLICATION)
    if (APPLICATION_DYN)
        timeoutSeconds = APPLICATION->settings()->get("RequestTimeout").toInt();
#endif

    if (timeoutSeconds <= 0)
        return;

    m_stallTimeoutMs = qMax(5, timeoutSeconds) * 1000;
    m_lastKnownBytes = 0;
    m_stallClock.start();
    m_stallTimer.start(qBound(1000, m_stallTimeoutMs / 4, 5000));
}

void Aria2Download::stopStallWatch()
{
    m_stallTimer.stop();
}

void Aria2Download::checkStall()
{
    if (m_finished || m_gid.isEmpty() || m_stallTimeoutMs <= 0) {
        stopStallWatch();
        return;
    }
    if (m_stallClock.elapsed() < m_stallTimeoutMs)
        return;
    handleStall();
}

void Aria2Download::handleStall()
{
    stopStallWatch();

    const int seconds = m_stallTimeoutMs / 1000;
    const QString reason = tr("aria2 received no data for %1 s").arg(seconds);
    qCWarning(taskDownloadLogC) << getUid().toString() << reason;

    m_error = QNetworkReply::TimeoutError;
    m_errorString = reason;
    m_fallbackPending = true;

    if (!m_gid.isEmpty()) {
        Aria2Manager::instance()->removeDownload(m_gid);
        return;
    }
    m_finished = true;
    QFile::remove(m_tempPath);
    m_fallbackPending = false;
    startQtFallback(reason, "aria2-stall");
}

}  // namespace Net
