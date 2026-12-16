// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <QHash>
#include <QList>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>

#include <functional>
#include <memory>

#include "api/ApiTypes.h"
#include "tasks/Task.h"

class UserInteraction;
class Task;
class LauncherApiStreams;

/**
 * Stable service boundary for alternate launcher user interfaces.
 *
 * CLI, TUI and MCP share the same registry. New GUI
 * domains can register an adapter here without changing the CLI/MCP transport or
 * moving the upstream GUI implementation. The API intentionally exposes only Qt Core
 * values; no QWidget, model, or page type crosses this boundary.
 */
class LauncherApi final : public QObject {
   public:
    using Handler = std::function<QJsonObject(const QJsonObject&, UserInteraction&)>;
    using BackgroundHandler = std::function<QJsonObject(const QJsonObject&)>;

    explicit LauncherApi(QObject* parent = nullptr);
    ~LauncherApi() override;
    QString sessionId() const { return m_sessionId; }
    // Nested task adapters borrow the originating transport's identity.
    void setSessionId(const QString& id) { m_sessionId = id; m_ownsSession = false; }
    void disconnectSession();

    QJsonObject execute(const QString& operation, const QJsonObject& parameters, UserInteraction& interaction);
    QJsonArray describe() const;
    void registerOperation(ApiOperation operation, Handler handler);
    // Background handlers must not access the launcher models or request user interaction.
    void registerBackgroundOperation(ApiOperation operation, BackgroundHandler handler);
    std::function<QJsonObject()> prepareBackgroundOperation(const QString& operation, const QJsonObject& parameters) const;
    /** Track a domain task so CLI/MCP cancellation reaches domain adapters. */
    // Async adapters retain task ownership and the outer write lease through completion.
    struct InstallStep {
        std::function<Task::Ptr()> create;
        QStringList keys;
    };
    bool deferInstall = false;
    QList<InstallStep> installSteps;
    std::function<QJsonObject()> installResult;
    QString installLease;
    void trackTask(Task* task);
    void clearTrackedTask(Task* task);
    void cancelCurrent();
    /** Return the task currently tracked by this API operation, if any. */
    Task* currentTask() const;
    bool isCancellationRequested() const { return m_cancelRequested; }
    QJsonArray streamNotifications();
    /** Snapshot of the most recently registered task, including its terminal state. */
    QString latestTaskId() const;
    QJsonObject latestTaskSnapshot() const;

   private:
    struct RegisteredOperation {
        ApiOperation metadata;
        Handler handler;
        BackgroundHandler backgroundHandler;
    };

    struct TrackedTask {
        QPointer<Task> task;
        QJsonObject snapshot;
    };

    QJsonObject taskStatus(const QJsonObject& parameters) const;
    QJsonObject taskList(const QJsonObject& parameters) const;
    QJsonObject taskCancel(const QJsonObject& parameters);
    QJsonObject snapshotTask(const QString& taskId, Task* task) const;
    QHash<QString, RegisteredOperation> m_operations;
    QHash<QString, TrackedTask> m_tasks;
    QStringList m_taskOrder;
    QList<QPointer<Task>> m_activeTasks;
    std::unique_ptr<LauncherApiStreams> m_streams;
    QString m_sessionId;
    bool m_ownsSession = true;
    bool m_disconnected = false;
    int m_executeDepth = 0;
    bool m_cancelRequested = false;
};
