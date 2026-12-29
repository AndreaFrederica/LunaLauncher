// SPDX-License-Identifier: MPL-2.0

#include "LauncherApi.h"
#include "StartupDiagnostics.h"
#include <QElapsedTimer>
#include "InstanceCollaboration.h"
#include "AsyncTaskRuntime.h"
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <utility>

#include "api/LauncherApiCore.h"
#include <QSet>
#include <QScopedValueRollback>
#include <QStringList>

#include "api/ApiTypes.h"
#include "api/LauncherApiInstances.h"
#include "api/LauncherApiDomains.h"
#include "api/LauncherApiFiles.h"
#include "cli/ScopedUserInteraction.h"
#include "api/LauncherApiResources.h"
#include "api/LauncherApiServer.h"
#include "api/LauncherApiMultiplayer.h"
#include "api/LauncherApiServers.h"
#include "api/LauncherApiNeo.h"
#include "api/LauncherApiExports.h"
#include "api/LauncherApiComponents.h"
#include "api/LauncherApiCatalog.h"
#include "api/LauncherApiSpecial.h"
#include "api/LauncherApiIntegrations.h"
#include "api/LauncherApiAppearance.h"
#include "api/LauncherApiPacks.h"
#include "api/LauncherApiStreams.h"
#include "api/LauncherApiObjects.h"
#include "tasks/Task.h"

namespace {
using ApiSchema::stringProperty;
using ApiSchema::boolProperty;
using ApiSchema::objectSchema;

QString validateInput(const QJsonValue& value, const QJsonObject& schema, const QString& path = "parameters")
{
    const auto type = schema.value("type").toString();
    if ((!type.isEmpty() && type == "object" && !value.isObject()) ||
        (type == "array" && !value.isArray()) || (type == "string" && !value.isString()) ||
        (type == "boolean" && !value.isBool()) || (type == "number" && !value.isDouble()) ||
        (type == "integer" && (!value.isDouble() || std::floor(value.toDouble()) != value.toDouble())))
        return QStringLiteral("%1 must be %2.").arg(path, type);
    if (value.isDouble() && ((schema.contains("minimum") && value.toDouble() < schema.value("minimum").toDouble()) ||
                             (schema.contains("maximum") && value.toDouble() > schema.value("maximum").toDouble())))
        return QStringLiteral("%1 is outside its permitted range.").arg(path);
    if (value.isObject()) {
        const auto object = value.toObject();
        for (const auto& key : schema.value("required").toArray())
            if (!object.contains(key.toString())) return QStringLiteral("%1.%2 is required.").arg(path, key.toString());
        const auto properties = schema.value("properties").toObject();
        for (auto it = properties.begin(); it != properties.end(); ++it) {
            if (!object.contains(it.key())) continue;
            const auto error = validateInput(object.value(it.key()), it.value().toObject(), path + '.' + it.key());
            if (!error.isEmpty()) return error;
        }
    }
    if (value.isArray() && schema.value("items").isObject()) {
        int i = 0;
        for (const auto& item : value.toArray()) {
            const auto error = validateInput(item, schema.value("items").toObject(), QStringLiteral("%1[%2]").arg(path).arg(i++));
            if (!error.isEmpty()) return error;
        }
    }
    return {};
}

}  // namespace

LauncherApi::LauncherApi(QObject* parent) : QObject(parent), m_sessionId(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    QElapsedTimer timer;
    timer.start();
    const auto target = objectSchema({ { "instance", stringProperty("Instance ID.") } }, { "instance" });
    registerOperation({ "instance.lock.status", "Read the optional exclusive editing lock.", target, "instances" },
        [this](const QJsonObject& p, UserInteraction&) { return InstanceCollaboration::instance().status(p.value("instance").toString(), sessionId()); });
    for (const bool acquire : { true, false }) {
        registerOperation({ acquire ? "instance.lock.acquire" : "instance.lock.release",
                            acquire ? "Acquire an exclusive instance editing lock for this connection." : "Release this connection's editing lock.",
                            target, "instances", true },
            [this, acquire](const QJsonObject& p, UserInteraction&) {
                return InstanceCollaboration::instance().lock(p.value("instance").toString(), sessionId(), acquire);
            });
    }
    registerLauncherApiStartup(*this);
    registerLauncherApiSettings(*this);
    registerLauncherApiStores(*this);
    registerLauncherApiInstalledResources(*this);
    registerLauncherApiAccounts(*this);
    registerLauncherApiInstanceManagement(*this);
    registerOperation({ "api.describe", "Describe all operations and their input schemas.", objectSchema({}) },
                      [this](const QJsonObject&, UserInteraction&) { return ApiResult::success(describe()); });
    registerOperation({ "task.list",
                        "List tasks tracked by the launcher API, including completed snapshots, nested child tasks, and transfer metadata.",
                        objectSchema({ { "runningOnly", boolProperty("Only return tasks that are currently running.") } }),
                        "tasks" },
                      [this](const QJsonObject& parameters, UserInteraction&) { return taskList(parameters); });
    registerOperation({ "task.status",
                        "Read progress, status, cancellation capabilities, nested child tasks, byte counters, transfer speed, and failure details for a tracked task.",
                        objectSchema({ { "taskId", stringProperty("Task UUID. Omit to inspect the current operation task.") } }),
                        "tasks" },
                      [this](const QJsonObject& parameters, UserInteraction&) { return taskStatus(parameters); });
    registerOperation({ "task.cancel",
                        "Request cancellation of a running task.",
                        objectSchema({ { "taskId", stringProperty("Task UUID. Omit to cancel the current operation task.") } }),
                        "tasks",
                        true },
                      [this](const QJsonObject& parameters, UserInteraction&) { return taskCancel(parameters); });
    registerInstanceApiOperations(*this);
    registerLauncherApiDomains(*this);
    registerLauncherApiFiles(*this);
    registerLauncherApiResourceOperations(*this);
    registerLauncherApiServerOperations(*this);
    registerLauncherApiMultiplayerOperations(*this);
    registerLauncherApiServerListOperations(*this);
    registerLauncherApiNeoOperations(*this);
    registerLauncherApiExportOperations(*this);
    registerLauncherApiComponentOperations(*this);
    registerLauncherApiCatalogOperations(*this);
    registerLauncherApiSpecialOperations(*this);
    registerLauncherApiIntegrationOperations(*this);
    registerLauncherApiAppearanceOperations(*this);
    registerLauncherApiPackOperations(*this);
    m_streams = std::make_unique<LauncherApiStreams>(*this);
    registerOperation({ "api.batch", "Execute up to 100 operations sequentially; returns individual results, without rollback. Recursive batches are rejected.",
        objectSchema({ { "operations", QJsonObject{ { "type", "array" }, { "items", objectSchema({
            { "operation", stringProperty("Operation name.") }, { "parameters", QJsonObject{ { "type", "object" } } } }, { "operation" }) } } },
            { "stopOnError", boolProperty("Stop at the first failed operation.", true) } }, { "operations" }), "batch", true },
        [this](const QJsonObject& p, UserInteraction& interaction) {
            const auto operations = p.value("operations").toArray();
            if (operations.isEmpty() || operations.size() > 100) return ApiResult::failure("Batch size must be 1 to 100.", 2);
            for (const auto& item : operations) {
                const auto name = item.toObject().value("operation").toString();
                if (name == "api.batch" || !m_operations.contains(name)) return ApiResult::failure("Unknown operation or recursive batch: " + name, 2);
            }
            QJsonArray results;
            bool complete = true;
            for (const auto& item : operations) {
                if (isCancellationRequested()) { complete = false; break; }
                const auto request = item.toObject();
                const auto result = execute(request.value("operation").toString(), request.value("parameters").toObject(), interaction);
                results.append(result);
                if (!result.value("ok").toBool()) {
                    complete = false;
                    if (p.value("stopOnError").toBool(true)) break;
                }
            }
            return ApiResult::success(QJsonObject{ { "results", results }, { "complete", complete },
                { "executed", results.size() }, { "remaining", operations.size() - results.size() }, { "cancelled", isCancellationRequested() } });
        });
    if (StartupDiagnostics::enabled())
        qInfo() << "[Startup][API] operations" << m_operations.size() << "registration ms" << timer.elapsed();
}

LauncherApi::~LauncherApi()
{
    if (m_ownsSession && !m_disconnected && APPLICATION_DYN && !QCoreApplication::closingDown())
        InstanceCollaboration::instance().disconnectSession(m_sessionId);
}

void LauncherApi::disconnectSession()
{
    if (m_disconnected || !m_ownsSession) return;
    m_disconnected = true;
    InstanceCollaboration::instance().disconnectSession(m_sessionId);
    AsyncTaskRuntime::instance().disconnectSession(m_sessionId);
}

QJsonObject LauncherApi::execute(const QString& operation, const QJsonObject& parameters, UserInteraction& interaction)
{
    if (const auto background = prepareBackgroundOperation(operation, parameters))
        return background();
    ScopedUserInteraction interactionScope(interaction, [this] { return isCancellationRequested(); });
    if (!m_executeDepth) m_cancelRequested = false;
    QScopedValueRollback<int> depth(m_executeDepth, m_executeDepth + 1);
    const auto it = m_operations.constFind(operation);
    if (it == m_operations.constEnd()) {
        auto result = ApiResult::failure(QStringLiteral("Unknown API operation: %1").arg(operation), 2);
        result.insert("apiVersion", 1);
        result.insert("operation", operation);
        return result;
    }
    const auto validation = validateInput(parameters, it->metadata.inputSchema);
    QString access;
    auto& shared = InstanceCollaboration::instance();
    auto result = validation.isEmpty() ? shared.begin(sessionId(), operation, parameters, access,
        deferInstall && (operation == "resource.install-version" || operation == "resource.install-with-dependencies")) : ApiResult::failure(validation, 2);
    if (result.isEmpty()) {
        result = it->handler(parameters, interaction);
        if (m_executeDepth == 1 && !installSteps.isEmpty() && installLease.isEmpty())
            installLease = access;
        else
            shared.end(access, result.value("ok").toBool() && installSteps.isEmpty());
    }
    if (!result.contains("apiVersion"))
        result.insert("apiVersion", 1);
    result.insert("operation", operation);
    return result;
}

QJsonArray LauncherApi::describe() const
{
    QStringList names = m_operations.keys();
    std::sort(names.begin(), names.end());

    QJsonArray result;
    for (const auto& name : names)
        result.append(m_operations.value(name).metadata.toJson());
    return result;
}

void LauncherApi::registerOperation(ApiOperation operation, Handler handler)
{
    if (operation.name.isEmpty() || !handler)
        return;
    // Copy the key before moving the metadata.  The key and value are passed
    // to QHash::insert in one expression, whose argument evaluation order is
    // unspecified; moving operation first could otherwise clear operation.name
    // before QHash copied it, leaving every registration under an empty key.
    const auto key = operation.name;
    if (m_operations.contains(key)) {
        qWarning() << "Duplicate launcher API registration:" << key;
        return;
    }
    RegisteredOperation registered{ std::move(operation), std::move(handler), {} };
    m_operations.insert(key, std::move(registered));
}

void LauncherApi::registerBackgroundOperation(ApiOperation operation, BackgroundHandler handler)
{
    if (operation.name.isEmpty() || !handler)
        return;
    const auto key = operation.name;
    if (m_operations.contains(key)) {
        qWarning() << "Duplicate launcher API registration:" << key;
        return;
    }
    m_operations.insert(key, RegisteredOperation{ std::move(operation), {}, std::move(handler) });
}

std::function<QJsonObject()> LauncherApi::prepareBackgroundOperation(const QString& operation, const QJsonObject& parameters) const
{
    const auto it = m_operations.constFind(operation);
    if (it == m_operations.constEnd() || !it->backgroundHandler)
        return {};
    const auto validation = validateInput(parameters, it->metadata.inputSchema);
    return [operation, parameters, validation, handler = it->backgroundHandler] {
        auto result = validation.isEmpty() ? handler(parameters) : ApiResult::failure(validation, 2);
        if (!result.contains("apiVersion"))
            result.insert("apiVersion", 1);
        result.insert("operation", operation);
        return result;
    };
}

void LauncherApi::trackTask(Task* task)
{
    if (!task)
        return;
    const auto taskId = task->getUid().toString(QUuid::WithoutBraces);
    auto& record = m_tasks[taskId];
    if (!record.task) {
        record.task = task;
        m_taskOrder.append(taskId);
        connect(task, &Task::finished, this, [this, taskId] {
            const auto it = m_tasks.find(taskId);
            if (it != m_tasks.end() && it->task)
                it->snapshot = snapshotTask(taskId, it->task);
            if (it != m_tasks.end())
                m_activeTasks.removeAll(it->task);
        });
    }
    record.snapshot = snapshotTask(taskId, task);
    // A nested operation can temporarily own cancellation. Restore its parent
    // when the nested wait ends, including when a task is deleted by its owner.
    m_activeTasks.removeAll(QPointer<Task>());
    if (!task->isFinished())
        m_activeTasks.append(task);
    // Do not retain a QHash reference while removing entries, or evict a task
    // which still needs to receive cancellation and completion updates.
    for (qsizetype i = 0; m_taskOrder.size() > 64 && i < m_taskOrder.size();) {
        const auto expired = m_taskOrder.at(i);
        const auto tracked = m_tasks.value(expired).task;
        if (expired != taskId && (!tracked || tracked->isFinished())) {
            m_tasks.remove(expired);
            m_taskOrder.removeAt(i);
        } else {
            ++i;
        }
    }
}

void LauncherApi::clearTrackedTask(Task* task)
{
    if (task) {
        const auto taskId = task->getUid().toString(QUuid::WithoutBraces);
        const auto it = m_tasks.find(taskId);
        if (it != m_tasks.end())
            it->snapshot = snapshotTask(taskId, task);
    }
    const auto index = m_activeTasks.lastIndexOf(task);
    if (index >= 0)
        m_activeTasks.removeAt(index);
}

void LauncherApi::cancelCurrent()
{
    m_cancelRequested = true;
    if (auto* task = currentTask())
        task->abort();
}

Task* LauncherApi::currentTask() const
{
    for (auto it = m_activeTasks.crbegin(); it != m_activeTasks.crend(); ++it) {
        if (*it)
            return it->data();
    }
    return nullptr;
}

QJsonObject LauncherApi::snapshotTask(const QString& taskId, Task* task) const
{
    return LauncherApiModel::TaskObject(task).snapshot(taskId);
}

QString LauncherApi::latestTaskId() const
{
    return m_taskOrder.isEmpty() ? QString() : m_taskOrder.constLast();
}

QJsonObject LauncherApi::latestTaskSnapshot() const
{
    const auto taskId = latestTaskId();
    if (taskId.isEmpty()) return {};
    const auto it = m_tasks.constFind(taskId);
    if (it == m_tasks.constEnd()) return {};
    return it->task ? snapshotTask(taskId, it->task) : it->snapshot;
}

QJsonObject LauncherApi::taskStatus(const QJsonObject& parameters) const
{
    const auto requestedId = parameters.value("taskId").toString().trimmed();
    const auto active = currentTask();
    const auto activeId = active ? active->getUid().toString(QUuid::WithoutBraces) : QString();
    const auto taskId = requestedId.isEmpty() ? activeId : requestedId;

    if (taskId.isEmpty())
        return ApiResult::failure(QObject::tr("There is no current task."), 2);

    const auto it = m_tasks.constFind(taskId);
    if (it != m_tasks.constEnd()) {
        if (it->task)
            return ApiResult::success(snapshotTask(taskId, it->task));
        return ApiResult::success(it->snapshot);
    }
    if (active && activeId == taskId)
        return ApiResult::success(snapshotTask(taskId, active));
    return ApiResult::failure(QObject::tr("Task not found: %1").arg(taskId), 2);
}

QJsonObject LauncherApi::taskList(const QJsonObject& parameters) const
{
    const bool runningOnly = parameters.value("runningOnly").toBool(false);
    QJsonArray tasks;
    QSet<QString> seen;
    for (const auto& taskId : m_taskOrder) {
        const auto it = m_tasks.constFind(taskId);
        if (it == m_tasks.constEnd())
            continue;
        const auto item = it->task ? snapshotTask(taskId, it->task) : it->snapshot;
        if (runningOnly && !item.value("running").toBool())
            continue;
        tasks.append(item);
        seen.insert(taskId);
    }
    if (const auto active = currentTask()) {
        const auto taskId = active->getUid().toString(QUuid::WithoutBraces);
        if (!seen.contains(taskId) && (!runningOnly || active->isRunning()))
            tasks.append(snapshotTask(taskId, active));
    }
    return ApiResult::success(tasks);
}

QJsonObject LauncherApi::taskCancel(const QJsonObject& parameters)
{
    const auto requestedId = parameters.value("taskId").toString().trimmed();
    Task* task = nullptr;
    QString taskId = requestedId;
    if (requestedId.isEmpty()) {
        task = currentTask();
        if (task)
            taskId = task->getUid().toString(QUuid::WithoutBraces);
    } else {
        const auto it = m_tasks.find(requestedId);
        if (it != m_tasks.end())
            task = it->task;
        if (!task) {
            const auto active = currentTask();
            if (active && active->getUid().toString(QUuid::WithoutBraces) == requestedId)
                task = active;
        }
    }
    if (!task)
        return ApiResult::failure(taskId.isEmpty() ? QObject::tr("There is no current task.")
                                                           : QObject::tr("Task not found: %1").arg(taskId),
                                         2);
    if (!task->isRunning())
        return ApiResult::success(QJsonObject{ { "cancelled", false }, { "alreadyFinished", true },
                                                      { "task", snapshotTask(taskId, task) } });
    if (!task->canAbort())
        return ApiResult::failure(QObject::tr("Task cannot be cancelled: %1").arg(taskId), 2);
    const bool cancelled = task->abort();
    if (cancelled) m_cancelRequested = true;
    return ApiResult::success(QJsonObject{ { "cancelled", cancelled }, { "task", snapshotTask(taskId, task) } });
}

QJsonArray LauncherApi::streamNotifications()
{
    return m_streams->notifications();
}
