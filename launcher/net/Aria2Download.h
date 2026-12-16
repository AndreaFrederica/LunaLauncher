// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QElapsedTimer>
#include <QTimer>

#include "net/Aria2Manager.h"
#include "net/Request.h"

namespace Net {

class Aria2Download : public Request {
    Q_OBJECT

   public:
    using Ptr = shared_qobject_ptr<Aria2Download>;

    explicit Aria2Download(QString path);

    static bool shouldUseFor(const QUrl& url);
    static Request::Ptr makeCached(QUrl url, MetaEntryPtr entry, Options options = Option::NoOptions);
    static Request::Ptr makeFile(QUrl url, QString path, Options options = Option::NoOptions);

    bool abort() override;
    int replyStatusCode() const override { return m_usingQt ? Request::replyStatusCode() : m_statusCode; }
    QNetworkReply::NetworkError error() const override { return m_usingQt ? Request::error() : m_error; }
    QString errorString() const override { return m_usingQt ? Request::errorString() : m_errorString; }

   protected slots:
    void executeTask() override;

   private slots:
    void aria2DownloadChanged(const QString& gid, const Net::Aria2DownloadInfo& info);
    void aria2DownloadGidChanged(const QString& oldGid, const QString& newGid, const Net::Aria2DownloadInfo& info);
    void checkStall();

   private:
    void startQtFallback(const QString& reason, const QString& route);
    void finishFromTempFile();
    void commitVerifiedFile(const QByteArray& md5, int retries);
    void discardOutput();
    QJsonObject buildAria2Options(QNetworkRequest& request) const;

    /// Mirror of the Qt transfer timeout: abandon the download when aria2 stops
    /// transferring bytes for RequestTimeout seconds.
    void startStallWatch();
    void stopStallWatch();
    void handleStall();

   private:
    QString m_targetPath;
    QString m_tempPath;
    QString m_gid;
    quint64 m_attempt = 0;
    bool m_adding = false;
    MetaEntryPtr m_cacheEntry;
    bool m_isEternal = false;
    bool m_finished = false;
    bool m_fallbackPending = false;
    int m_statusCode = -1;
    QNetworkReply::NetworkError m_error = QNetworkReply::NoError;
    QString m_errorString;

    QTimer m_stallTimer;
    QElapsedTimer m_stallClock;
    qint64 m_lastKnownBytes = 0;
    int m_stallTimeoutMs = 0;
};

}  // namespace Net
