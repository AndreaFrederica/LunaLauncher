// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *  Copyright (C) 2023 Rachel Powers <508861+Ryex@users.noreply.github.com>
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include "Request.h"
#include "TransferDiagnostics.h"
#include "HttpDate.h"
#include "ByteArraySink.h"
#include "ChecksumValidator.h"
#include "FileSink.h"
#include <QFile>
#include <QHash>
#include <optional>
#include <QHttpMultiPart>
#include <type_traits>

#include <QDateTime>
#include <QFileInfo>
#include <QNetworkReply>
#include <QUrl>
#include <QTimer>
#include <algorithm>
#include <memory>

#if defined(LAUNCHER_APPLICATION)
#include "Application.h"
#include "DownloadDiagnostics.h"
#include "Aria2Download.h"
#include "ApiHeaderProxy.h"
#include "MetaCacheSink.h"
#include "LunaDownloadTask.h"
#include "LunaHttpReply.h"
#include "minecraft/auth/LocalYggdrasil.h"
#include "settings/SettingsObject.h"
#endif
#include "BuildConfig.h"

#include "MMCTime.h"
#include "StringUtils.h"

#include <QMutex>
#include <QSet>
#include "minecraft/MirrorDownload.h"
namespace Net {
namespace {
QMutex g_http2Mutex;
QSet<QString> g_http2DisabledHosts;

QString http2HostKey(const QUrl& url)
{
    if (!url.isValid() || url.host().isEmpty())
        return {};
    return url.host().toLower() + (url.port() > 0 ? QStringLiteral(":%1").arg(url.port()) : QString());
}

bool isHttp2ProtocolError(QNetworkReply::NetworkError error)
{
    return error == QNetworkReply::ProtocolFailure || error == QNetworkReply::ProtocolInvalidOperationError ||
           error == QNetworkReply::ProxyConnectionClosedError;
}
}  // namespace

void Request::disableHttp2ForHost(const QUrl& url)
{
    const auto key = http2HostKey(url);
    if (key.isEmpty())
        return;
    QMutexLocker lock(&g_http2Mutex);
    g_http2DisabledHosts.insert(key);
}

bool Request::isHttp2DisabledForHost(const QUrl& url)
{
    const auto key = http2HostKey(url);
    if (key.isEmpty())
        return false;
    QMutexLocker lock(&g_http2Mutex);
    return g_http2DisabledHosts.contains(key);
}

void Request::resetHttp2HostCache()
{
    QMutexLocker lock(&g_http2Mutex);
    g_http2DisabledHosts.clear();
}



void Request::initializeOptions(Options options)
{
    m_options = options;
#if defined(LAUNCHER_APPLICATION)
    if (options.testFlag(Option::AddAPIHeaders))
        addHeaderProxy(std::make_unique<ApiHeaderProxy>());
#endif
}

Request::Ptr Request::makeCustomRequest(const Spec& spec)
{
    auto request = Ptr(new Request());
    request->m_method = spec.method;
    request->m_data = spec.data;
    request->m_requestStatus = spec.status;
    request->m_url = spec.url;
    request->initializeOptions(spec.options);
    request->setObjectName(spec.name.isEmpty() ? spec.url.toString() : spec.name);
    request->logCat = spec.method == HttpMethod::Get ? taskDownloadLogC : taskUploadLogC;
    return request;
}

#if defined(LAUNCHER_APPLICATION)
auto Request::makeCached(QUrl url, MetaEntryPtr entry, Options options) -> Request::Ptr
{
    const bool useNative = !options.testFlag(Option::RequireResponseHeaders) && !options.testFlag(Option::ForceQt) && !LocalYggdrasil::instance().isCacheUrl(url);
    if (useNative && LunaDownloadTask::shouldUseFor(url) && entry->isStale() && !QFileInfo::exists(entry->getFullPath())) {
        return LunaDownloadTask::makeCached(std::move(url), entry, options);
    }
    if (useNative && Aria2Download::shouldUseFor(url) && entry->isStale() && !QFileInfo::exists(entry->getFullPath())) {
        return Aria2Download::makeCached(std::move(url), entry, options);
    }
    auto dl = makeCustomRequest({ HttpMethod::Get, url, {}, options, QStringLiteral("CACHE:") + url.toString() });
    auto md5Node = new ChecksumValidator(QCryptographicHash::Md5);
    auto cachedNode = new MetaCacheSink(entry, md5Node, options.testFlag(Option::MakeEternal));
    dl->m_sink.reset(cachedNode);
    return dl;
}
#endif

auto Request::makeFile(QUrl url, QString path, Options options) -> Request::Ptr
{
#if defined(LAUNCHER_APPLICATION)
    if (!options.testFlag(Option::ForceQt) && LunaDownloadTask::shouldUseFor(url)) {
        return LunaDownloadTask::makeFile(std::move(url), std::move(path), options);
    }
    if (!options.testFlag(Option::ForceQt) && Aria2Download::shouldUseFor(url)) {
        return Aria2Download::makeFile(std::move(url), std::move(path), options);
    }
#endif
    auto dl = makeCustomRequest({ HttpMethod::Get, url, {}, options, QStringLiteral("FILE:") + url.toString() });
    dl->m_sink.reset(new FileSink(std::move(path)));
    return dl;
}

namespace {
std::optional<QCryptographicHash::Algorithm> algorithmForHashType(const QString& type)
{
    static const QHash<QString, QCryptographicHash::Algorithm> algorithms = {
        { QStringLiteral("md5"), QCryptographicHash::Md5 },
        { QStringLiteral("sha1"), QCryptographicHash::Sha1 },
        { QStringLiteral("sha256"), QCryptographicHash::Sha256 },
        { QStringLiteral("sha512"), QCryptographicHash::Sha512 },
    };
    auto it = algorithms.find(type.trimmed().toLower());
    if (it == algorithms.end())
        return std::nullopt;
    return *it;
}
}  // namespace

void Request::setExpectedIntegrity(const QString& hashType, const QString& hash, qint64 expectedSize)
{
    m_expectedHashType = hashType.trimmed().toLower();
    m_expectedHash = hash.trimmed();
    m_expectedSize = expectedSize;

    if (!m_sink)
        return;
    m_sink->setExpectedSize(expectedSize);
    if (m_expectedHash.isEmpty())
        return;

    // Unknown hash types are ignored instead of failing the download: some
    // providers may add new algorithms before the launcher knows about them.
    if (auto algorithm = algorithmForHashType(m_expectedHashType))
        m_sink->addValidator(new ChecksumValidator(*algorithm, m_expectedHash));
}

bool Request::verifyFileIntegrity(const QString& path, QString* error) const
{
    auto fail = [error](const QString& reason) {
        if (error)
            *error = reason;
        return false;
    };

    QFileInfo info(path);
    if (!info.exists() || !info.isFile())
        return fail(QObject::tr("file %1 does not exist").arg(path));

    if (m_expectedSize >= 0 && info.size() != m_expectedSize)
        return fail(QObject::tr("size mismatch for %1 (expected %2, got %3)").arg(path).arg(m_expectedSize).arg(info.size()));

    if (m_expectedHash.isEmpty())
        return true;

    auto algorithm = algorithmForHashType(m_expectedHashType);
    if (!algorithm)
        return true;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QObject::tr("could not open %1: %2").arg(path, file.errorString()));

    QCryptographicHash digest(*algorithm);
    if (!digest.addData(&file))
        return fail(QObject::tr("could not hash %1: %2").arg(path, file.errorString()));

    const QString actual = QString::fromLatin1(digest.result().toHex());
    if (actual.compare(m_expectedHash, Qt::CaseInsensitive) != 0)
        return fail(QObject::tr("%1 checksum mismatch for %2 (expected %3, got %4)")
                        .arg(m_expectedHashType, path, m_expectedHash, actual));

    return true;
}

static std::pair<Request::Ptr, QByteArray*> bufferedRequest(const Request::Spec& spec)
{
    auto request = Request::makeCustomRequest(spec);
    auto sink = std::make_unique<ByteArraySink>();
    auto* output = sink->output();
    request->setSink(std::move(sink));
    return { request, output };
}

std::pair<Request::Ptr, QByteArray*> Request::makeByteArray(const QUrl& url, Options options)
{
    return bufferedRequest({ HttpMethod::Get, url, {}, options, QStringLiteral("GET:") + url.toString() });
}

std::pair<Request::Ptr, QByteArray*> Request::makeByteArray(const QUrl& url, QByteArray data, Options options)
{
    return bufferedRequest({ HttpMethod::Post, url, std::move(data), options, QStringLiteral("POST:") + url.toString() });
}

QNetworkReply* Request::getReply(QNetworkRequest& request)
{
    const auto method = m_method.toString().toLatin1();
    const auto sendBytes = [&](const QByteArray& data) {
        if (m_method == HttpMethod::Post) {
            if (!request.hasRawHeader("Content-Type"))
                request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
            return m_network->post(request, data);
        }
        if (m_method == HttpMethod::Put)
            return m_network->put(request, data);
        return m_network->sendCustomRequest(request, method, data);
    };
    return std::visit([&](const auto& body) -> QNetworkReply* {
        using T = std::decay_t<decltype(body)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
            if (m_method == HttpMethod::Get) {
                auto source = property("progressSource").toMap();
                if (!source.isEmpty()) {
                    source.insert("requestUrl", request.url().toString());
                    source.insert("requestStartedAt", QDateTime::currentMSecsSinceEpoch());
                    setProperty("progressSource", source);
                }
#if defined(LAUNCHER_APPLICATION)
                auto& cache = LocalYggdrasil::instance();
                const bool gateway = cache.isCacheUrl(request.url());
                if (gateway) {
                    // The gateway owns conditional revalidation. Forwarding Qt's validators
                    // would bypass its disk cache and prevent stale-on-error responses.
                    request.setRawHeader("If-None-Match", {});
                    request.setRawHeader("If-Modified-Since", {});
                }
                const bool buffered = dynamic_cast<ByteArraySink*>(m_sink.get());
                const bool cached = dynamic_cast<MetaCacheSink*>(m_sink.get());
                // Only API-provider headers belong on the download transport. In
                // particular, keep custom auth/session requests on their manager.
                const bool downloadHeaders = std::all_of(m_headerProxies.begin(), m_headerProxies.end(),
                    [](const auto& proxy) { return dynamic_cast<const ApiHeaderProxy*>(proxy.get()) != nullptr; });
                if ((buffered || cached || gateway) && downloadHeaders && m_fallbackRoute.isEmpty() &&
                    !m_options.testFlag(Option::ForceQt) && request.url().userInfo().isEmpty() &&
                    LunaDownloadTask::shouldUseFor(request.url()) && (gateway || m_network.data() == APPLICATION->network().data())) {
                    auto& lib = LunaDownloadLibrary::instance();
                    const bool available = lib.load() && lib.supportsHttp();
                    if (available) {
                        if (auto reply = LunaHttpReply::start(request, gateway))
                            return reply;
                    }
                    // Only allow a configured fallback before dispatch, not on HTTP errors or stalls.
                    const auto reason = available ? ".NET-start" : ".NET-load";
                    if (!APPLICATION->settings()->get("LunaDownloadFallbackToQt").toBool()) {
                        recordTransfer(".NET", available ? "start" : "load");
                        m_writeError = tr("Could not start .NET HTTP transport");
                        return nullptr;
                    }
                    m_fallbackRoute = reason;
                }
                if (gateway)
                    return cache.cacheNetwork()->get(request);
#endif
                return m_network->get(request);
            }
            if (m_method == HttpMethod::Head) return m_network->head(request);
            if (m_method == HttpMethod::Delete) return m_network->deleteResource(request);
            return sendBytes({});
        } else if constexpr (std::is_same_v<T, QByteArray>) {
            return sendBytes(body);
        } else {
            if (!body) {
                m_writeError = tr("Missing request body factory");
                return nullptr;
            }
            auto value = body();
            if (!value) {
                m_writeError = value.error();
                return nullptr;
            }
            if constexpr (std::is_same_v<T, ByteArrayFactory>) {
                return sendBytes(*value);
            } else {
                if (!*value) {
                    m_writeError = tr("Request body factory returned no data source");
                    return nullptr;
                }
                auto* reply = m_method == HttpMethod::Post ? m_network->post(request, *value)
                              : m_method == HttpMethod::Put ? m_network->put(request, *value)
                                                            : m_network->sendCustomRequest(request, method, *value);
                if (reply)
                    (*value)->setParent(reply);
                else
                    (*value)->deleteLater();
                return reply;
            }
        }
    }, m_data);
}

void Request::setFallbackUrls(const QList<QUrl>& urls)
{
    m_fallbackUrls.clear();
    m_fallbackIndex = 0;
    for (const auto& url : urls) {
        if (!url.isValid() || url.isEmpty() || url == m_url || m_fallbackUrls.contains(url))
            continue;
        m_fallbackUrls.append(url);
    }
    m_isMirrorRequest = !m_fallbackUrls.isEmpty();
}

bool Request::tryNextFallback()
{
    m_retryTimer.stop();
    while (m_fallbackIndex < m_fallbackUrls.size()) {
        const auto next = m_fallbackUrls.at(m_fallbackIndex++);
        if (!next.isValid() || next == m_url)
            continue;

        qCWarning(logCat) << getUid().toString() << "Mirror request failed; trying fallback URL:" << next;
        if (m_sink)
            m_sink->abort();
        releaseReply();
        m_url = next;
        m_redirectCount = 0;
        m_retry_count = 0;
        m_retryTimer.start(0);
        return true;
    }
    return false;
}

void Request::addValidator(Validator* v)
{
    m_sink->addValidator(v);
}

void Request::start()
{
    if (!isRunning()) {
        // A new NetJob attempt starts at the original source, unlike an in-flight retry.
        if (m_initialUrl.isEmpty())
            m_initialUrl = m_url;
        else
            m_url = m_initialUrl;
        m_fallbackIndex = 0;
        m_retry_count = 0;
        m_redirectCount = 0;
        m_abortRequested = false;
        m_usingQt = false;
        m_fallbackRoute.clear();
        setProperty("transfer", QVariant());
        m_retryTimer.stop();
    }
    Task::start();
}

void Request::recordTransfer(const QString& engine, const QString& route, int activeChunks)
{
    QJsonObject info{ { "engine", engine }, { "route", route } };
    if (activeChunks >= 0)
        info.insert("activeChunks", activeChunks);
    const auto previous = property("transfer").toJsonObject();
    if (previous == info)
        return;
    setProperty("transfer", info);
    // Log routing, never signed URLs, request bodies, headers or raw provider errors.
    // Sample frequent routes rather than writing a line per asset or progress event.
    if (previous.value("route") != route || previous.value("engine") != engine) {
        const auto count = TransferDiagnostics::instance().record(engine, route);
        if (count == 1 || count % 1000 == 0)
            qCInfo(taskDownloadLogC) << "Transfer route" << engine << route << "count" << count;
    }
}

void Request::executeTask()
{
    if (!isRunning() || m_abortRequested)
        return;
    m_usingQt = true;
    // No content length is available until the response arrives.
    setProgress(0, -1);
    m_writeError.clear();
    if (!m_sink) {
        emitFailed(tr("No response sink set for request"));
        return;
    }
    if (m_network == nullptr) {
#if defined(LAUNCHER_APPLICATION)
        if (APPLICATION_DYN)
            m_network = APPLICATION->network();
#endif
        if (!m_network) {
            emitFailed(tr("No network manager set for request"));
            return;
        }
    }
    m_lastStatusCode = -1;
    m_lastError = QNetworkReply::NoError;
    m_lastErrorString.clear();
    setStatus(tr("Requesting %1").arg(StringUtils::truncateUrlHumanFriendly(m_url, 80)));

    if (!isRunning() || m_abortRequested)
        return;

    QNetworkRequest request(m_url);
    if (isHttp2DisabledForHost(m_url))
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setMaximumRedirectsAllowed(10);
    const auto initResult = m_sink->init(request);
    if (!initResult) {
        m_sink->abort();
        emitFailed(initResult.error());
        return;
    }
    if (*initResult == Sink::InitType::CacheHit) {
        recordTransfer("cache", "hit");
        emitSucceeded();
        return;
    }

#if defined(LAUNCHER_APPLICATION)
    auto user_agent = APPLICATION->getUserAgent();
#else
    auto user_agent = BuildConfig.USER_AGENT;
#endif

    request.setHeader(QNetworkRequest::UserAgentHeader, user_agent.toUtf8());
    for (auto& header_proxy : m_headerProxies) {
        header_proxy->writeHeaders(request);
    }

#if defined(LAUNCHER_APPLICATION)
    request.setTransferTimeout(APPLICATION->settings()->get("RequestTimeout").toInt() * 1000);
#else
    request.setTransferTimeout();
#endif

    m_last_progress_time = m_clock.now();
    m_last_progress_bytes = 0;

    if (!m_requestStatus.isEmpty()) {
        setStatus(m_requestStatus);
        if (!isRunning() || m_abortRequested)
            return;
    }
    QString route = m_fallbackRoute;
    if (route.isEmpty()) {
        if (property("progressSource").toMap().value("kind").toString() == "metadata")
            route = "metadata";
        else if (m_options.testFlag(Option::ForceQt))
            route = "forced";
        else if (request.hasRawHeader("If-None-Match") || request.hasRawHeader("If-Modified-Since"))
            route = "revalidate";
        else if (dynamic_cast<ByteArraySink*>(m_sink.get()))
            route = "buffered";
        else
            route = dynamic_cast<FileSink*>(m_sink.get()) ? "file" : "request";
#if defined(LAUNCHER_APPLICATION)
        if (m_method == HttpMethod::Get && LocalYggdrasil::instance().isCacheUrl(request.url()))
            route = "gateway";
#endif
    }
    auto rep = getReply(request);
    if (rep) {
#if defined(LAUNCHER_APPLICATION)
        if (dynamic_cast<LunaHttpReply*>(rep))
            recordTransfer(".NET", route);
        else
#endif
            recordTransfer("Qt", m_fallbackRoute.isEmpty() ? route : m_fallbackRoute);
    }
    if (rep == nullptr) {
        if (isRunning()) {
            m_sink->abort();
            m_lastErrorString = m_writeError.isEmpty() ? tr("Request backend did not create a network reply") : m_writeError;
            emitFailed(m_lastErrorString);
        }
        return;
    }
#if defined(LAUNCHER_APPLICATION)
    DownloadDiagnostics::begin(this, property("transfer").toJsonObject().value("engine").toString());
#endif
    m_reply.reset(rep);
    connect(rep, &QNetworkReply::uploadProgress, this, &Request::onProgress);
    connect(rep, &QNetworkReply::downloadProgress, this, &Request::onProgress);
    connect(rep, &QNetworkReply::finished, this, &Request::downloadFinished);
    connect(rep, &QNetworkReply::sslErrors, this, &Request::sslErrors);
    connect(rep, &QNetworkReply::readyRead, this, &Request::downloadReadyRead);
}

void Request::onProgress(qint64 bytesReceived, qint64 bytesTotal)
{
    auto now = m_clock.now();
    auto elapsed = now - m_last_progress_time;

    // use milliseconds for speed precision
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
    auto bytes_received_since = bytesReceived - m_last_progress_bytes;
    const auto dl_speed_bps = elapsed_ms.count() > 0 ? static_cast<double>(bytes_received_since) / elapsed_ms.count() * 1000 : 0.0;
    const auto remaining_time_s = dl_speed_bps > 0 ? (bytesTotal - bytesReceived) / dl_speed_bps : 0;

    //: Current amount of bytes downloaded, out of the total amount of bytes in the download
    QString dl_progress =
        tr("%1 / %2").arg(StringUtils::humanReadableFileSize(bytesReceived)).arg(StringUtils::humanReadableFileSize(bytesTotal));

    QString dl_speed_str;
    if (elapsed_ms.count() > 0) {
        auto str_eta = bytesTotal > 0 ? Time::humanReadableDuration(remaining_time_s) : tr("unknown");
        //: Download speed, in bytes per second (remaining download time in parenthesis)
        dl_speed_str = tr("%1 /s (%2)").arg(StringUtils::humanReadableFileSize(dl_speed_bps)).arg(str_eta);
    } else {
        //: Download speed at 0 bytes per second
        dl_speed_str = tr("0 B/s");
    }

    setDetails(dl_progress + "\n" + dl_speed_str);

    setTransferRate(static_cast<qint64>(std::max(0.0, dl_speed_bps)));
    setProgress(bytesReceived, bytesTotal);
}

void Request::sslErrors(const QList<QSslError>& errors)
{
    int i = 1;
    for (auto error : errors) {
        qCCritical(logCat) << getUid().toString() << "Request" << m_url.toString() << "SSL Error #" << i << " : " << error.errorString();
        auto cert = error.certificate();
        qCCritical(logCat) << getUid().toString() << "Certificate in question:\n" << cert.toText();
        i++;
    }
}

void Request::releaseReply()
{
    if (m_reply) {
        disconnect(m_reply.get(), nullptr, this, nullptr);
        m_reply.reset();
    }
}

void Request::downloadFinished()
{
    if (!m_reply || sender() != m_reply.get() || !isRunning())
        return;
    m_lastStatusCode = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    m_lastError = m_reply->error();
#if defined(LAUNCHER_APPLICATION)
    if (DownloadDiagnostics::enabled())
        DownloadDiagnostics::write(this, "response", {{"http", m_lastStatusCode}, {"networkError", int(m_lastError)}});
#endif
    m_lastErrorString = m_reply->errorString();
    if (m_lastError == QNetworkReply::TimeoutError)
        recordTransfer(property("transfer").toJsonObject().value("engine").toString(), "stall");
    if (m_abortRequested) {
        releaseReply();
        m_sink->abort();
        emitAborted();
        return;
    }

    const auto retry = [this](int delay) {
        releaseReply();
        m_sink->abort();
        m_retryTimer.setTimerType(Qt::PreciseTimer);
        m_retryTimer.start(delay);
        setTransferRate(0);
    };
    const auto fail = [this](QString reason) {
        if (tryNextFallback())
            return;
        releaseReply();
        m_sink->abort();
        m_lastErrorString = reason.isEmpty() ? tr("Request failed") : reason;
        emitFailed(m_lastErrorString);
    };
    if (!m_writeError.isEmpty()) {
        fail(m_writeError);
        return;
    }
    if (m_method == HttpMethod::Get && m_url.scheme() == "https" && !m_lastStatusCode &&
        property("transfer").toJsonObject().value("engine") == "Qt" &&
        isHttp2ProtocolError(m_lastError) && !isHttp2DisabledForHost(m_url)) {
        disableHttp2ForHost(m_url);
        retry(0);
        return;
    }
#if defined(LAUNCHER_APPLICATION)
    if (m_isMirrorRequest && (m_lastError != QNetworkReply::NoError || m_lastStatusCode >= 400))
        MirrorDownload::reportFailure(m_url.toString(), m_lastStatusCode);
#endif
    if (m_lastStatusCode == 429 && (m_isMirrorRequest || m_options.testFlag(Option::AutoRetry)) && ++m_retry_count < MAX_RETRIES) {
        const auto header = m_reply->rawHeader("Retry-After").trimmed();
        constexpr qint64 maxDelay = 300000;
        qint64 delay = (m_isMirrorRequest ? 100 : 1000) << (m_retry_count - 1);
        bool numeric = false;
        const auto seconds = header.toLongLong(&numeric);
        if (numeric && seconds >= 0) {
            delay = qMax(delay, qMin(seconds, maxDelay / 1000) * 1000);
        } else if (!header.isEmpty()) {
            const auto date = parseHttpDate(header);
            if (date.isValid())
                delay = qMax(delay, QDateTime::currentDateTimeUtc().msecsTo(date));
        }
        retry(static_cast<int>(qMin(delay, maxDelay)));
        return;
    }
    if (m_lastError != QNetworkReply::NoError || m_lastStatusCode >= 400) {
        if (m_lastError != QNetworkReply::OperationCanceledError && m_options.testFlag(Option::AcceptLocalFiles) && m_sink->hasLocalData()) {
            releaseReply();
            m_sink->abort();
            emitSucceeded();
        } else {
            if (m_lastStatusCode >= 400 && m_lastStatusCode < 600 && !m_lastErrorString.startsWith(QStringLiteral("HTTP %1").arg(m_lastStatusCode)))
                m_lastErrorString = QStringLiteral("HTTP %1: %2").arg(m_lastStatusCode).arg(m_lastErrorString);
            fail(m_lastErrorString);
        }
        return;
    }
    // Only follow redirect responses. A 201 Location identifies a new resource.
    if (m_lastStatusCode == 301 || m_lastStatusCode == 302 || m_lastStatusCode == 303 || m_lastStatusCode == 307 || m_lastStatusCode == 308) {
        const auto location = QUrl::fromEncoded(m_reply->rawHeader("Location"), QUrl::TolerantMode);
        const auto target = m_reply->url().resolved(location);
        if (location.isEmpty() || !target.isValid() || (target.scheme() != "http" && target.scheme() != "https") ||
            (m_reply->url().scheme() == "https" && target.scheme() != "https")) {
            fail(tr("Invalid redirect for %1").arg(m_url.toString()));
        } else if (++m_redirectCount > 10) {
            fail(tr("Too many redirects while requesting %1").arg(m_url.toString()));
        } else {
            m_url = target;
            retry(0);
        }
        return;
    }

    // Some replies only expose their final bytes when finished is delivered.
    consumeAvailableData();
    if (!m_writeError.isEmpty()) {
        fail(m_writeError);
        return;
    }
    const auto result = m_sink->finalize(*m_reply.get());
    if (!result) {
#if defined(LAUNCHER_APPLICATION)
        if (m_isMirrorRequest) MirrorDownload::reportFailure(m_url.toString(), m_lastStatusCode, true);
#endif
        fail(result.error());
        return;
    }
#if defined(LAUNCHER_APPLICATION)
    if (m_isMirrorRequest) MirrorDownload::reportSuccess(m_url.toString());
#endif
    releaseReply();
    emitSucceeded();
}

void Request::consumeAvailableData()
{
    if (!m_writeError.isEmpty() || m_reply->bytesAvailable() <= 0)
        return;
    auto data = m_reply->readAll();
    if (data.isEmpty())
        return;
    if (auto result = m_sink->write(data); !result) {
        m_writeError = result.error();
        if (m_writeError.isEmpty())
            m_writeError = tr("Failed to write response data");
    }
}

void Request::downloadReadyRead()
{
    if (isRunning() && !m_abortRequested && m_reply && sender() == m_reply.get())
        consumeAvailableData();
}

auto Request::abort() -> bool
{
    if (!isRunning() || m_abortRequested)
        return true;
    m_abortRequested = true;
    m_retryTimer.stop();
    if (m_reply && !m_reply->isFinished()) {
        m_reply->abort();
        return true;
    }
    releaseReply();
    if (m_sink)
        m_sink->abort();
    emitAborted();
    return true;
}

int Request::replyStatusCode() const
{
    return m_reply ? m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : m_lastStatusCode;
}

QNetworkReply::NetworkError Request::error() const
{
    return m_reply ? m_reply->error() : m_lastError;
}

QUrl Request::url() const
{
    return m_url;
}

QString Request::errorString() const
{
    return m_reply ? m_reply->errorString() : m_lastErrorString;
}
}  // namespace Net
