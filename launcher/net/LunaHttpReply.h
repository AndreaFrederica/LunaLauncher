// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "LunaDownloadLibrary.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QTimer>
#include <cstring>
#include <utility>

namespace Net {

// QNetworkReply is only the sink-facing adapter. Neither sockets nor HTTP run in Qt.
class LunaHttpReply final : public QNetworkReply {
   public:
    static LunaHttpReply* start(const QNetworkRequest& request, bool gateway)
    {
        QJsonObject headers;
        for (const auto& name : request.rawHeaderList())
            headers.insert(QString::fromLatin1(name), QString::fromLatin1(request.rawHeader(name)));
        const int timeout = request.transferTimeout() > 0 ? request.transferTimeout() : 60000;
        QJsonObject spec{ { "url", request.url().toString(QUrl::FullyEncoded) }, { "headers", headers },
                          { "timeout", timeout }, { "gateway", gateway } };
        int id = LunaDownloadLibrary::instance().startHttp(QJsonDocument(spec).toJson(QJsonDocument::Compact));
        return id > 0 ? new LunaHttpReply(request, id, timeout) : nullptr;
    }

    ~LunaHttpReply() override { release(); }
    void abort() override { complete(OperationCanceledError, tr("Request cancelled")); }
    qint64 bytesAvailable() const override { return m_buffer.size() + QNetworkReply::bytesAvailable(); }

   protected:
    qint64 readData(char* data, qint64 size) override
    {
        const auto n = qMin<qint64>(size, m_buffer.size());
        if (!n)
            return isFinished() ? -1 : 0;
        std::memcpy(data, m_buffer.constData(), n);
        m_buffer.remove(0, n);
        return n;
    }

   private:
    LunaHttpReply(const QNetworkRequest& request, int id, int timeout) : m_id(id), m_timeout(timeout)
    {
        setRequest(request);
        setUrl(request.url());
        setOperation(QNetworkAccessManager::GetOperation);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        m_idle.start();
        m_timer.setSingleShot(true);
        connect(&m_timer, &QTimer::timeout, this, &LunaHttpReply::poll);
        m_timer.start(0);
    }

    void release()
    {
        m_timer.stop();
        if (m_id)
            LunaDownloadLibrary::instance().releaseHttp(std::exchange(m_id, 0));
    }

    void complete(NetworkError error = NoError, const QString& message = {})
    {
        if (isFinished())
            return;
        release();
        setFinished(true);
        if (error != NoError)
            setError(error, message);
        emit finished();
    }

    void applyHeaders(const char* json)
    {
        const auto response = QJsonDocument::fromJson(json).object();
        m_status = response.value("status").toInt();
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, m_status);
        setUrl(QUrl(response.value("url").toString()));
        const auto headers = response.value("headers").toObject();
        for (auto it = headers.begin(); it != headers.end(); ++it)
            setRawHeader(it.key().toLatin1(), it.value().toString().toLatin1());
    }

    void poll()
    {
        auto& lib = LunaDownloadLibrary::instance();
        // Drain at most 512 KiB per event loop turn. Never wait on the network here.
        char block[65536];
        for (int i = 0; i < 8 && m_id; ++i) {
            const char* metadata = nullptr;
            int n = lib.readHttp(m_id, block, sizeof(block), &metadata);
            if (n == -2 || (!n && m_idle.elapsed() > m_timeout))
                return complete(TimeoutError, tr(".NET HTTP request timed out"));
            if (!n) {
                m_timer.start(15);
                return;
            }
            m_idle.restart();
            if (n == -4 && metadata) {
                applyHeaders(metadata);
                lib.freeHttpHeaders(metadata);
            } else if (n > 0) {
                m_received += n;
                m_buffer.append(block, n);
                emit readyRead();
                if (m_id)
                    emit downloadProgress(m_received, hasRawHeader("Content-Length") ? rawHeader("Content-Length").toLongLong() : -1);
            } else if (n != -1 || !m_status) {
                return complete(UnknownNetworkError, tr(".NET HTTP transfer failed"));
            } else if (m_status >= 400) {
                NetworkError error = UnknownContentError;
                switch (m_status) {
                    case 401: error = AuthenticationRequiredError; break;
                    case 403: error = ContentAccessDenied; break;
                    case 404: error = ContentNotFoundError; break;
                    case 500: error = InternalServerError; break;
                    case 503: error = ServiceUnavailableError; break;
                }
                return complete(error, tr("HTTP %1").arg(m_status));
            } else {
                return complete();
            }
        }
        if (m_id)
            m_timer.start(0);
    }

    int m_id;
    int m_timeout;
    int m_status = 0;
    qint64 m_received = 0;
    QTimer m_timer;
    QElapsedTimer m_idle;
    QByteArray m_buffer;
};

}  // namespace Net
