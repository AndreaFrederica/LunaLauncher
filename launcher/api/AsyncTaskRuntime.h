// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include "tasks/Task.h"

class BaseInstance;
class UserInteraction;

/**
 * Event-driven task runtime for the Neo UI.
 *
 * All state transitions happen on the Qt main thread. Background work is
 * represented by ordinary Qt Tasks, while the runtime owns admission control,
 * resource leases, cancellation, deadlines, task snapshots and a small crash
 * journal.
 */
class AsyncTaskRuntime final : public QObject {
    Q_OBJECT

   public:
    static AsyncTaskRuntime& instance();

    QJsonObject start(const QString& operation, const QJsonObject& parameters, UserInteraction& interaction, const QString& sessionId);
    // An absent viewer is always public, including restored history.
    QJsonObject status(const QString& taskId, const QString& sessionId = {}) const;
    QJsonArray snapshots(const QString& sessionId = {}) const;
    QJsonObject list(const QString& sessionId = {}) const;
    QJsonObject cancel(const QString& taskId, const QString& sessionId, bool skipGameFiles = false);
    QJsonObject respond(const QJsonObject& parameters, const QString& sessionId);
    void disconnectSession(const QString& sessionId);
    static const QStringList& operations();
    bool hasUnfinishedTasks() const {
        for (const auto& record : m_records) if (!record.finished) return true;
        return false;
    }

    static constexpr int maxActive = 6;

   signals:
    void taskChanged(const QJsonObject& snapshot);

   private:
    enum class StopReason { NotRequested, User, Deadline };

    struct Record {
        QString id;
        QString operation;
        QString owner;
        QString writeToken;
        bool dispatching = false;
        bool finishing = false;
        QJsonObject parameters;
        QSet<QString> reads;
        QSet<QString> writes;
        QString conflictKey;
        QString idempotencyKey;
        bool allowEmbeddedDownloadPage = false;
        QString state = "queued";
        QString status;
        QString error;
        QString errorCode;
        QJsonArray warnings;
        bool requiresInstance = false;
        QPointer<BaseInstance> target;
        QPointer<BaseInstance> worldSource;
        QString instanceId;
        QString instanceReference;
        QString sourceInstanceId;
        QString sourceInstanceReference;
        QString loginAccountId;
        QString createdInstanceId;
        QString createdInstanceReference;
        QStringList profileBindings;
        QHash<QString, QPointer<BaseInstance>> legacyEndpoints;
        qint64 pid = -1;
        QString deviceCode;
        QString deviceUrl;
        int deviceExpiresIn = 0;
        qint64 progress = 0;
        qint64 total = 0;
        bool finished = false;
        StopReason stopReason = StopReason::NotRequested;
        int priority = 0;
        int deadlineMs = 0;
        qint64 queuedAt = 0;
        qint64 startedAt = 0;
        qint64 finishedAt = 0;
        Task::Ptr task{};
        QSet<QString> instancesBefore;
        QTimer* deadline = nullptr;
    };

    explicit AsyncTaskRuntime(QObject* parent = nullptr);

    void pump();
    bool canAcquire(const Record& record) const;
    void acquire(const Record& record);
    void release(const Record& record);
    void dispatch(const QString& id);
    void startRecord(const Record& record);
    void watchTask(const QString& id, const Task::Ptr& task, const QString& status = {});
    void armDeadline(const QString& id);
    QJsonObject stop(const QString& taskId, StopReason reason, const QString& viewer = {});
    void finish(const QString& taskId, bool success, const QString& error = {}, const QString& instanceId = {});
    void emitChanged(const Record& record);
    QJsonObject snapshot(const Record& record, const QString& sessionId = {}) const;
    void addResourceKeys(Record& record) const;
    int deadlineFor(const QString& operation) const;
    void loadJournal();
    void saveJournal() const;
    void pruneRecords();

    QHash<QString, Record> m_records;
    QStringList m_order;
    QStringList m_pending;
    bool m_pumping = false;
    QHash<QString, int> m_readerCounts;
    QSet<QString> m_writers;
    int m_active = 0;
    QTimer* m_tick = nullptr;
};
