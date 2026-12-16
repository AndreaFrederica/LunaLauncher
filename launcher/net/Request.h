// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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

#pragma once

#include <QNetworkReply>
#include <QTimer>
#include <QUrl>
#include <chrono>
#include <array>
#include <expected>
#include <functional>
#include <variant>
#include <vector>
#include <utility>
#include "EnumWrapper.h"
#include <memory>

#include "HeaderProxy.h"
#include "HttpMetaCache.h"
#include "Sink.h"
#include "Validator.h"

#include "QObjectPtr.h"
#include "net/Logging.h"
#include "tasks/Task.h"

class QHttpMultiPart;
namespace Net {
enum class HttpMethodValue : std::uint8_t {
    Get,
    Post,
    Put,
    Patch,
    Delete,
    Head,
    Options,
    Connect,
    Trace,
};
struct HttpMethod : EnumWrapper<HttpMethod, HttpMethodValue> {
    static constexpr auto invalid() { return Get; };
    static constexpr auto mapping()
    {
        return std::array{ std::pair{ Get, "GET" },         std::pair{ Post, "POST" },       std::pair{ Put, "PUT" },
                           std::pair{ Patch, "PATCH" },     std::pair{ Delete, "DELETE" },   std::pair{ Head, "HEAD" },
                           std::pair{ Options, "OPTIONS" }, std::pair{ Connect, "CONNECT" }, std::pair{ Trace, "TRACE" } };
    };
    using enum HttpMethodValue;
    using Base = EnumWrapper<HttpMethod, HttpMethodValue>;
    using Base::Base; /* inherit ctor */
};

class Request : public Task {
    Q_OBJECT
   protected:
    explicit Request() : Task()
    {
        m_retryTimer.setSingleShot(true);
        connect(&m_retryTimer, &QTimer::timeout, this, [this] {
            if (!isRunning() || m_abortRequested || m_reply)
                return;
            // A Qt retry stays on Qt until NetJob starts a new attempt.
            if (m_usingQt)
                Request::executeTask();
            else
                executeTask();
        });
    }

   public:
    using Ptr = shared_qobject_ptr<class Request>;
    enum class Option { NoOptions = 0, AcceptLocalFiles = 1, MakeEternal = 2, ForceQt = 4, AutoRetry = 8, AddAPIHeaders = 16, RequireResponseHeaders = 32 };
    Q_DECLARE_FLAGS(Options, Option)
    using DeviceFactory = std::function<std::expected<QIODevice*, QString>()>;
    using MultiPartFactory = std::function<std::expected<QHttpMultiPart*, QString>()>;
    using ByteArrayFactory = std::function<std::expected<QByteArray, QString>()>;
    using PostData = std::variant<std::monostate, QByteArray, DeviceFactory, MultiPartFactory, ByteArrayFactory>;
    using LogCatFunc = const QLoggingCategory& (*)();

    struct Spec {
        HttpMethod method = HttpMethod::Get;
        QUrl url{};
        Request::PostData data;
        Options options = Option::NoOptions;
        QString name{};
        QString status{};
    };

    static Ptr makeCustomRequest(const Spec& spec);
#if defined(LAUNCHER_APPLICATION)
    static Ptr makeCached(QUrl url, MetaEntryPtr entry, Options options = Option::NoOptions);
#endif
    static Ptr makeFile(QUrl url, QString path, Options options = Option::NoOptions);
    void setExpectedIntegrity(const QString& hashType, const QString& hash, qint64 expectedSize = -1);
    bool verifyFileIntegrity(const QString& path, QString* error = nullptr) const;
    QString expectedHash() const { return m_expectedHash; }
    qint64 expectedSize() const { return m_expectedSize; }
    static std::pair<Ptr, QByteArray*> makeByteArray(const QUrl& url, Options options = Option::NoOptions);
    static std::pair<Ptr, QByteArray*> makeByteArray(const QUrl& url, QByteArray data, Options options = Option::NoOptions);
    void setSink(std::unique_ptr<Sink> sink) { m_sink = std::move(sink); }
    void setLogCat(LogCatFunc category) { logCat = category; }

   public:
    ~Request() override = default;
    void start() override;
    void addValidator(Validator* v);
    auto abort() -> bool override;
    auto canAbort() const -> bool override { return true; }

    void setNetwork(shared_qobject_ptr<QNetworkAccessManager> network) { m_network = network; }
    void addHeaderProxy(std::unique_ptr<Net::HeaderProxy> proxy) { m_headerProxies.push_back(std::move(proxy)); }
    void enableAutoRetry(bool enabled)
    {
        if (enabled)
            m_options |= Option::AutoRetry;
        else
            m_options &= ~static_cast<int>(Option::AutoRetry);
    }

    static void disableHttp2ForHost(const QUrl& url);
    static bool isHttp2DisabledForHost(const QUrl& url);
    static void resetHttp2HostCache();
    QUrl url() const;
    void setUrl(QUrl url)
    {
        m_url = std::move(url);
        m_initialUrl = m_url;
    }
    /// Set the official URL to fall back to when a mirror request keeps failing.
    /// Setting this also marks the request as a mirror request so 429 responses
    /// are retried and then switched to this URL.
    void setFallbackUrl(const QUrl& url)
    {
        setFallbackUrls(QList<QUrl>{ url });
    }
    /// Set the ordered URLs to try after the current request fails. The list
    /// may contain multiple mirrors and should end with the official URL.
    void setFallbackUrls(const QList<QUrl>& urls);
    QUrl fallbackUrl() const { return m_fallbackUrls.value(0); }
    QList<QUrl> downloadUrls() const { return QList<QUrl>{m_url} + m_fallbackUrls.mid(m_fallbackIndex); }
    virtual int replyStatusCode() const;
    virtual QNetworkReply::NetworkError error() const;
    virtual QString errorString() const;

   private:
    void releaseReply();
    void consumeAvailableData();
    QNetworkReply* getReply(QNetworkRequest&);
    HttpMethod m_method = HttpMethod::Get;
    PostData m_data;
    QString m_requestStatus;
    QString m_expectedHashType;
    QString m_expectedHash;
    qint64 m_expectedSize = -1;

   protected slots:
    void onProgress(qint64 bytesReceived, qint64 bytesTotal);
    void sslErrors(const QList<QSslError>& errors);
    void downloadFinished();
    void downloadReadyRead();
    void executeTask() override;

    /// Switch to the next mirror/official URL and restart this request.
    bool tryNextFallback();

   protected:
    std::unique_ptr<Sink> m_sink;
    void initializeOptions(Options options);
    Options m_options;
    void recordTransfer(const QString& engine, const QString& route, int activeChunks = -1);
    QString m_fallbackRoute;

    using logCatFunc = const QLoggingCategory& (*)();
    logCatFunc logCat = taskUploadLogC;

    std::chrono::steady_clock m_clock;
    std::chrono::time_point<std::chrono::steady_clock> m_last_progress_time;
    qint64 m_last_progress_bytes;

    shared_qobject_ptr<QNetworkAccessManager> m_network;

    /// the network reply
    unique_qobject_ptr<QNetworkReply> m_reply;
    // Authentication callers inspect the response after finished(), when the
    // reply has already been released. Keep the final response diagnostics.
    int m_lastStatusCode = -1;
    QNetworkReply::NetworkError m_lastError = QNetworkReply::NoError;
    QString m_lastErrorString;

    /// source URL
    QUrl m_url;
    QUrl m_initialUrl;
    std::vector<std::unique_ptr<Net::HeaderProxy>> m_headerProxies;

    /// Mirror retry state
    int m_retry_count = 0;
    bool m_isMirrorRequest = false;
    QList<QUrl> m_fallbackUrls;  // ordered mirror/official URLs after m_url
    int m_fallbackIndex = 0;
    QTimer m_retryTimer;
    bool m_usingQt = false;
    int m_redirectCount = 0;
    bool m_abortRequested = false;
    QString m_writeError;
    static const int MAX_RETRIES = 3;
};
}  // namespace Net

Q_DECLARE_OPERATORS_FOR_FLAGS(Net::Request::Options)
