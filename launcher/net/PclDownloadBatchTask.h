#pragma once

#include <QJsonArray>
#include <QElapsedTimer>
#include <QTimer>
#include <QQueue>

#include "net/PclDownloadTask.h"

namespace Net {

/** Runs a complete NetJob PCL queue through one native LoaderDownload batch. */
class PclDownloadBatchTask final : public Task {
    Q_OBJECT
public:
    explicit PclDownloadBatchTask(QList<PclDownloadTask::Ptr> tasks);
    bool abort() override;

protected slots:
    void executeTask() override;

private slots:
    void onNativeEvent(int taskId, int eventType, qint64 downloaded, qint64 total, qint64 speed, int threads);
    void pollProgress();

private:
    void complete(bool success, const QString& error = {});
    void updateFiles(const QJsonArray& files);

    QList<PclDownloadTask::Ptr> m_tasks;
    QTimer m_progressTimer;
    QElapsedTimer m_stallClock;
    QElapsedTimer m_rateClock;
    QQueue<QPair<qint64, qint64>> m_samples;
    qint64 m_lastDownloaded = 0;
    int m_stallTimeoutMs = 60000;
    int m_batchId = -1;
    QString m_stopReason;
    bool m_cancelled = false;
    bool m_done = false;
    bool m_recovering = false;
    struct Recovery {
        int index;
        int attempt;
        QString reason;
    };
    QQueue<Recovery> m_pending;
    QSet<int> m_active;
    int m_retryLimit = 0;
    int m_parallel = 1;
    void scheduleRecovery();
    void startRecovery(Recovery item);
};

} // namespace Net
