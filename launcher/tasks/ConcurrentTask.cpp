// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (c) 2023 Rachel Powers <508861+Ryex@users.noreply.github.com>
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
#include "ConcurrentTask.h"

#include <QDebug>
#include <QFileInfo>
#include <QUrl>
#include <utility>
#include "tasks/Task.h"

namespace {
QString childLabel(Task* task)
{
    if (!task) return {};
    const auto name = task->objectName();
    for (const auto& prefix : { QStringLiteral("FILE:"), QStringLiteral("CACHE:"), QStringLiteral("BYTES:"),
                                QStringLiteral("ARIA2_FILE:"), QStringLiteral("ARIA2_CACHE:"),
                                QStringLiteral("PCL_FILE:"), QStringLiteral("PCL_CACHE:") }) {
        if (name.startsWith(prefix)) {
            const auto fileName = QFileInfo(QUrl(name.mid(prefix.size())).path()).fileName();
            if (!fileName.isEmpty()) return fileName;
        }
    }
    return name;
}
}

ConcurrentTask::ConcurrentTask(QString task_name, int max_concurrent) : Task(), m_total_max_size(max_concurrent)
{
    setObjectName(task_name);
}

ConcurrentTask::~ConcurrentTask()
{
    for (auto task : m_doing) {
        if (task)
            task->disconnect(this);
    }
}

auto ConcurrentTask::getStepProgress() const -> TaskStepProgressList
{
    return m_task_progress.values();
}

QList<Task*> ConcurrentTask::getSubTasks() const
{
    QList<Task*> result;
    result.reserve(m_queue.size() + m_doing.size() + m_done.size());
    for (const auto& task : m_queue)
        if (task) result.append(task.get());
    for (const auto& task : m_doing)
        if (task) result.append(task.get());
    for (const auto& task : m_done)
        if (task) result.append(task.get());
    return result;
}

void ConcurrentTask::addTask(Task::Ptr task)
{
    if (task) {
        auto progress = std::make_shared<TaskStepProgress>(task->getUid());
        progress->label = childLabel(task.get());
        if (task->objectName().contains(':') && progress->label != task->objectName())
            progress->progressUnit = "bytes";
        m_task_progress.insert(task->getUid(), progress);
    }
    m_queue.append(task);
}

void ConcurrentTask::executeTask()
{
    if (!isRunning() || isStopping())
        return;
    for (auto i = 0; i < m_total_max_size; i++)
        QMetaObject::invokeMethod(this, &ConcurrentTask::executeNextSubTask, Qt::QueuedConnection);
}

bool ConcurrentTask::abort()
{
    if (!isRunning())
        return false;
    if (m_stopping)
        return m_abortAccepted;

    m_stopping = true;
    m_dispatchingAbort = true;
    m_abortAccepted = true;
    for (const auto& task : std::as_const(m_queue))
        m_failed.insert(task.get(), task);
    m_queue.clear();

    // abort() may synchronously remove a child, or merely request cancellation.
    const auto active = m_doing.values();
    for (const auto& task : active) {
        if (m_doing.contains(task.get()) && !m_pendingStarts.contains(task.get()))
            m_abortAccepted &= task->abort();
    }
    m_dispatchingAbort = false;
    const bool accepted = m_abortAccepted;
    finishAbortIfIdle();
    return accepted;
}

void ConcurrentTask::finishAbortIfIdle()
{
    if (!m_stopping || m_dispatchingAbort || !m_doing.isEmpty() || !isRunning())
        return;
    m_stopping = false;
    if (m_abortAccepted)
        emitAborted();
    else
        Task::emitFailed(tr("Failed to abort all running tasks."));
}

void ConcurrentTask::clear()
{
    Q_ASSERT(!isRunning());

    m_done.clear();
    m_succeeded.clear();
    m_failed.clear();
    m_queue.clear();
    m_task_progress.clear();
    m_task_transfer_rates.clear();

    m_progress = 0;
    setTransferRate(0);
}

void ConcurrentTask::executeNextSubTask()
{
    if (!isRunning() || isStopping()) {
        return;
    }
    if (m_doing.count() >= m_total_max_size) {
        return;
    }
    if (m_queue.isEmpty()) {
        if (m_doing.isEmpty()) {
            if (m_failed.isEmpty()) {
                emitSucceeded();
            } else if (m_failed.count() == 1) {
                auto task = m_failed.keys().first();
                auto reason = task->failReason();
                if (reason.isEmpty()) {  // clearly a bug somewhere
                    reason = tr("Task failed");
                }
                emitFailed(reason);
            } else {
                QStringList failReason;
                for (auto t : m_failed) {
                    auto reason = t->failReason();
                    if (!reason.isEmpty()) {
                        failReason << reason;
                    }
                }
                if (failReason.isEmpty()) {
                    emitFailed(tr("Multiple subtasks failed"));
                } else {
                    emitFailed(tr("Multiple subtasks failed\n%1").arg(failReason.join("\n")));
                }
            }
        }
        return;
    }

    startSubTask(m_queue.dequeue());
}

void ConcurrentTask::startSubTask(Task::Ptr next)
{
    connect(next.get(), &Task::succeeded, this, [this, next]() { subTaskSucceeded(next); });
    connect(next.get(), &Task::failed, this, [this, next](QString msg) { subTaskFailed(next, msg); });
    // this should never happen but if it does, it's better to fail the task than get stuck
    connect(next.get(), &Task::aborted, this, [this, next] { subTaskFailed(next, "Aborted"); });

    connect(next.get(), &Task::status, this, [this, next](QString msg) { subTaskStatus(next, msg); });
    connect(next.get(), &Task::details, this, [this, next](QString msg) { subTaskDetails(next, msg); });
    connect(next.get(), &Task::stepProgress, this, &ConcurrentTask::stepProgress);

    connect(next.get(), &Task::progress, this, [this, next](qint64 current, qint64 total) { subTaskProgress(next, current, total); });
    connect(next.get(), &Task::transferRate, this,
            [this, next](qint64 bytesPerSecond) { subTaskTransferRate(next, bytesPerSecond); });

    m_doing.insert(next.get(), next);
    m_pendingStarts.insert(next.get());

    auto task_progress = m_task_progress.value(next->getUid());
    if (!task_progress) {
        task_progress = std::make_shared<TaskStepProgress>(next->getUid());
        m_task_progress.insert(next->getUid(), task_progress);
    }
    task_progress->label = childLabel(next.get());
    task_progress->state = TaskStepState::Running;
    emit stepProgress(*task_progress);

    updateState();

    QMetaObject::invokeMethod(this, [this, next] {
        if (!m_pendingStarts.remove(next.get()))
            return;
        if (isStopping() || !isRunning()) {
            subTaskFinished(next, TaskStepState::Failed);
            return;
        }
        QMetaObject::invokeMethod(next.get(), &Task::start, Qt::AutoConnection);
    }, Qt::QueuedConnection);
}

void ConcurrentTask::subTaskFinished(Task::Ptr task, TaskStepState state)
{
    if (!m_doing.contains(task.get()))
        return;
    m_pendingStarts.remove(task.get());
    m_done.insert(task.get(), task);
    (state == TaskStepState::Succeeded ? m_succeeded : m_failed).insert(task.get(), task);

    m_doing.remove(task.get());
    m_task_transfer_rates.remove(task.get());
    updateTransferRate();

    auto& task_progress = *m_task_progress.value(task->getUid());
    task_progress.transfer = task->property("transfer").toJsonObject();
    task_progress.state = state;
    task_progress.transferRate = 0;
    disconnect(task.get(), 0, this, 0);

    emit stepProgress(task_progress);
    updateState();
    if (isStopping()) {
        QMetaObject::invokeMethod(this, &ConcurrentTask::finishAbortIfIdle, Qt::QueuedConnection);
        return;
    }
    QMetaObject::invokeMethod(this, &ConcurrentTask::executeNextSubTask, Qt::QueuedConnection);
}

void ConcurrentTask::subTaskSucceeded(Task::Ptr task)
{
    subTaskFinished(task, TaskStepState::Succeeded);
}

void ConcurrentTask::subTaskFailed(Task::Ptr task, [[maybe_unused]] const QString& msg)
{
    subTaskFinished(task, TaskStepState::Failed);
}

void ConcurrentTask::subTaskStatus(Task::Ptr task, const QString& msg)
{
    auto task_progress = m_task_progress.value(task->getUid());
    task_progress->status = msg;
    task_progress->state = TaskStepState::Running;

    emit stepProgress(*task_progress);

    if (totalSize() == 1) {
        setStatus(msg);
    }
}

void ConcurrentTask::subTaskDetails(Task::Ptr task, const QString& msg)
{
    auto task_progress = m_task_progress.value(task->getUid());
    task_progress->transfer = task->property("transfer").toJsonObject();
    task_progress->details = msg;
    task_progress->state = TaskStepState::Running;

    emit stepProgress(*task_progress);

    if (totalSize() == 1) {
        setDetails(msg);
    }
}

void ConcurrentTask::subTaskProgress(Task::Ptr task, qint64 current, qint64 total)
{
    auto task_progress = m_task_progress.value(task->getUid());

    task_progress->update(current, total);

    emit stepProgress(*task_progress);
    updateState();

    if (totalSize() == 1) {
        setProgress(task_progress->current, task_progress->total);
    }
}

void ConcurrentTask::subTaskTransferRate(Task::Ptr task, qint64 bytesPerSecond)
{
    m_task_transfer_rates.insert(task.get(), bytesPerSecond);
    auto task_progress = m_task_progress.value(task->getUid());
    if (task_progress) {
        task_progress->transferRate = bytesPerSecond;
        task_progress->state = TaskStepState::Running;
        emit stepProgress(*task_progress);
    }
    updateTransferRate();
}

void ConcurrentTask::updateTransferRate()
{
    qint64 totalBytesPerSecond = 0;
    for (const auto bytesPerSecond : std::as_const(m_task_transfer_rates)) {
        totalBytesPerSecond += bytesPerSecond;
    }
    setTransferRate(totalBytesPerSecond);
}

void ConcurrentTask::updateState()
{
    if (totalSize() > 1) {
        setProgress(m_done.count(), totalSize());
        setStatus(tr("Executing %1 task(s) (%2 out of %3 are done)")
                      .arg(QString::number(m_doing.count()), QString::number(m_done.count()), QString::number(totalSize())));
    } else {
        QString status = tr("Please wait...");
        if (m_queue.size() > 0) {
            status = tr("Waiting for a task to start...");
        } else if (m_doing.size() > 0) {
            status = tr("Executing 1 task:");
        } else if (m_done.size() > 0) {
            status = tr("Task finished.");
        }
        setStatus(status);
    }
}
