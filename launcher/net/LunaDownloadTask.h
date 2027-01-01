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

#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QTimer>

#include "net/Request.h"

namespace Net {

/**
 * Download request backed by the Luna.Download NativeAOT library.
 * Provides multi-chunk parallel download, resume and multi-URL failover
 * without an external process (unlike Aria2Download). Falls back to the
 * plain Qt download path when enabled in settings.
 */
class LunaDownloadTask : public Request {
    Q_OBJECT

   public:
    using Ptr = shared_qobject_ptr<LunaDownloadTask>;

    explicit LunaDownloadTask(QString path);
    ~LunaDownloadTask() override;

    static bool shouldUseFor(const QUrl& url);
    static Request::Ptr makeCached(QUrl url, MetaEntryPtr entry, Options options = Option::NoOptions);
    static Request::Ptr makeFile(QUrl url, QString path, Options options = Option::NoOptions);

    bool abort() override;
    QString targetPath() const { return m_targetPath; }
    QJsonObject fileDescriptor() const;
    void recordSourceStatus(const QJsonObject& file);
    void recordNativeError(const QJsonObject& file);
    void startBatchProxy();
    void recoverBatchFile(bool useQt, int sourceOffset);
    bool finishBatchProxy();
    void failBatchProxy(const QString& reason);
    int replyStatusCode() const override { return m_usingQt ? Request::replyStatusCode() : m_statusCode; }
    QNetworkReply::NetworkError error() const override { return m_usingQt ? Request::error() : m_error; }
    QString errorString() const override { return m_usingQt ? Request::errorString() : m_errorString; }

   protected slots:
    void executeTask() override;

   private slots:
    void onTaskEvent(int taskId, int eventType, qint64 downloaded, qint64 total, qint64 speed, int threads);
    void checkStall();

   private:
    void startQtFallback(const QString& reason, const QString& route);
    void finishDownload();
    void prepareOutput();
    void discardStagedOutput();
    void failOrAbort(const QString& reason);

    /// Start/stop the transfer-timeout watchdog. Mirrors QNetworkRequest::setTransferTimeout():
    /// the download is abandoned when no new bytes arrive for RequestTimeout seconds.
    void startStallWatch();
    void stopStallWatch();
    void handleStall();

   private:
    QString m_targetPath;
    QString m_outputPath;
    QString m_resumeId;
    int m_taskId = -1;
    MetaEntryPtr m_cacheEntry;
    bool m_isEternal = false;
    bool m_usingLuna = false;
    bool m_stalled = false;
    bool m_finished = false;
    bool m_batchProxy = false;
    bool m_recovery = false;
    bool m_recoveryQt = false;
    int m_sourceOffset = 0;
    QList<QUrl> orderedSources() const;
    int m_statusCode = -1;
    QNetworkReply::NetworkError m_error = QNetworkReply::NoError;
    QString m_errorString;

    QTimer m_stallTimer;
    QElapsedTimer m_stallClock;
    qint64 m_lastKnownBytes = 0;
    int m_stallTimeoutMs = 0;
};

}  // namespace Net
