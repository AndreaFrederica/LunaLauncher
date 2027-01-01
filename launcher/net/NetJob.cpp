// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 Rachel Powers <508861+Ryex@users.noreply.github.com>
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

#include "NetJob.h"
#include <QNetworkReply>
#include <algorithm>
#include <utility>
#include "net/Request.h"
#include "tasks/ConcurrentTask.h"
#if defined(LAUNCHER_APPLICATION)
#include "Application.h"
#include "BuildConfig.h"
#include "minecraft/MirrorDownload.h"
#include "net/Aria2Download.h"
#include "net/Aria2Manager.h"
#include "net/LunaDownloadBatchTask.h"
#include "net/LunaDownloadLibrary.h"
#include "net/LunaDownloadTask.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/NetworkJobFailedDialog.h"
#endif

QSet<NetJob*> NetJob::s_dynamicJobs;

NetJob::NetJob(QString job_name, shared_qobject_ptr<QNetworkAccessManager> network, int max_concurrent)
    : ConcurrentTask(job_name), m_network(network)
{
#if defined(LAUNCHER_APPLICATION)
    m_dynamicMaxConcurrent = max_concurrent < 0;
    if (APPLICATION_DYN && m_dynamicMaxConcurrent) {
        max_concurrent = qMax(1, APPLICATION->settings()->get("NumberOfConcurrentDownloads").toInt());
    }
#endif
    if (max_concurrent > 0)
        setMaxConcurrent(max_concurrent);
    if (m_dynamicMaxConcurrent)
        s_dynamicJobs.insert(this);
}

NetJob::~NetJob()
{
    s_dynamicJobs.remove(this);
}

void NetJob::applyRuntimeSettings()
{
#if defined(LAUNCHER_APPLICATION)
    if (!APPLICATION_DYN)
        return;
    const auto limit = qMax(1, APPLICATION->settings()->get("NumberOfConcurrentDownloads").toInt());
    for (auto* job : s_dynamicJobs) {
        if (!job || job->m_aria2Delegated)
            continue;
        job->setMaxConcurrent(limit);
        if (job->isRunning()) {
            // ConcurrentTask normally queues one refill after each child
            // finishes.  A live limit increase must fill every newly opened
            // slot immediately, otherwise changing 1 -> 6 still leaves five
            // downloads idle until the first child completes.
            const auto availableSlots = qMax(0, limit - job->m_doing.size());
            for (auto i = 0; i < availableSlots; ++i)
                QMetaObject::invokeMethod(job, &NetJob::executeNextSubTask, Qt::QueuedConnection);
        }
    }
#endif
}

void NetJob::refreshConfiguredConcurrency()
{
#if defined(LAUNCHER_APPLICATION)
    if (APPLICATION_DYN && m_dynamicMaxConcurrent && !m_aria2Delegated)
        setMaxConcurrent(qMax(1, APPLICATION->settings()->get("NumberOfConcurrentDownloads").toInt()));
#endif
}

auto NetJob::addNetAction(Net::Request::Ptr action) -> bool
{
    action->setNetwork(m_network);

    const auto taskId = action->getUid();
    connect(action.get(), &Task::progress, this, [this, taskId](qint64 current, qint64) { updateDownloadSpeed(taskId, current); });

    addTask(action);

    return true;
}

void NetJob::updateDownloadSpeed(const QUuid& taskId, qint64 downloadedBytes)
{
    auto& recorded = m_downloadedBytes[taskId];
    recorded = std::max(recorded, downloadedBytes);

    if (!m_speedTimer.isValid()) {
        m_speedTimer.start();
        return;
    }

    constexpr qint64 sampleIntervalMs = 250;
    const auto elapsedMs = m_speedTimer.elapsed();
    if (elapsedMs < sampleIntervalMs) {
        return;
    }

    qint64 totalDownloaded = 0;
    for (const auto bytes : std::as_const(m_downloadedBytes)) {
        totalDownloaded += bytes;
    }
    const auto bytesSinceLastSample = std::max<qint64>(0, totalDownloaded - m_lastSpeedSampleBytes);
    setTransferRate(bytesSinceLastSample * 1000 / elapsedMs);
    m_lastSpeedSampleBytes = totalDownloaded;
    m_speedTimer.restart();
}

void NetJob::executeTask()
{
    if (!isRunning() || isStopping())
        return;
    m_try = 1;
    m_manual_try = 0;
#if defined(LAUNCHER_APPLICATION)
    if (APPLICATION_DYN)
        m_retryLimit = qBound(0, APPLICATION->settings()->get("NetworkRetryLimit").toInt(), 99);
#endif
    m_aria2Delegated = false;
    m_lunaDelegated = false;
    m_lunaBatchTasks.clear();
    if (canDelegateWholeQueueToLuna()) {
        QList<Net::LunaDownloadTask::Ptr> tasks;
        tasks.reserve(m_queue.size());
        while (!m_queue.isEmpty()) {
            auto task = m_queue.dequeue();
            auto nativeTask = qSharedPointerDynamicCast<Net::LunaDownloadTask>(task);
            if (!nativeTask)
                return;
            tasks.append(std::move(nativeTask));
        }
        for (const auto& task : tasks)
            m_lunaBatchTasks.append(task.get());
        m_lunaDelegated = true;
        addTask(makeShared<Net::LunaDownloadBatchTask>(std::move(tasks)));
        setMaxConcurrent(1);
    }
    if (canDelegateWholeQueueToAria2()) {
        m_aria2Delegated = true;
        setMaxConcurrent(static_cast<int>(totalSize()));
        ConcurrentTask::executeTask();
        return;
    }

    refreshConfiguredConcurrency();
    ConcurrentTask::executeTask();
}

void NetJob::executeNextSubTask()
{
    if (!isRunning() || isStopping())
        return;
    if (m_queue.isEmpty() && m_doing.isEmpty() && !m_failed.isEmpty() && m_try <= m_retryLimit && (!m_lunaDelegated || m_try == 0)) {
        const bool manual = m_try == 0;
        ++m_try;
        for (auto it = m_failed.begin(); it != m_failed.end();) {
            // Request already tried the configured mirrors. Keep terminal 404s in the failure list.
            const auto* request = dynamic_cast<const Net::Request*>(it.value().get());
            if (!manual && request && request->replyStatusCode() == 404) {
                ++it;
                continue;
            }
            m_done.remove(it.key());
            m_queue.enqueue(it.value());
            it = m_failed.erase(it);
        }
    }
    refreshConfiguredConcurrency();
    ConcurrentTask::executeNextSubTask();
}

bool NetJob::canDelegateWholeQueueToAria2() const
{
#if defined(LAUNCHER_APPLICATION)
    if (!APPLICATION_DYN || !Net::Aria2Manager::instance()->isEnabledBySettings()) {
        return false;
    }
    if (m_queue.isEmpty() || !m_doing.isEmpty() || !m_done.isEmpty()) {
        return false;
    }
    for (const auto& task : m_queue) {
        if (!dynamic_cast<Net::Aria2Download*>(task.get())) {
            return false;
        }
    }
    return true;
#else
    return false;
#endif
}

bool NetJob::canDelegateWholeQueueToLuna() const
{
#if defined(LAUNCHER_APPLICATION)
    if (!APPLICATION_DYN || !BuildConfig.LUNA_DOWNLOAD_ENABLED || m_queue.isEmpty() || !m_doing.isEmpty() || !m_done.isEmpty())
        return false;
    if (APPLICATION->settings()->get("DownloadBackend").toInt() != 2)
        return false;
    for (const auto& task : m_queue) {
        auto* nativeTask = dynamic_cast<Net::LunaDownloadTask*>(task.get());
        if (!nativeTask || !Net::LunaDownloadTask::shouldUseFor(nativeTask->url()))
            return false;
    }
    // Let individual requests apply the user's fallback setting if loading fails.
    return LunaDownloadLibrary::instance().load();
#else
    return false;
#endif
}

auto NetJob::size() const -> int
{
    if (m_lunaDelegated)
        return m_lunaBatchTasks.size();
    return m_queue.size() + m_doing.size() + m_done.size();
}

auto NetJob::canAbort() const -> bool
{
    bool canFullyAbort = true;

    // can abort the downloads on the queue?
    for (auto part : m_queue)
        canFullyAbort &= part->canAbort();

    // can abort the active downloads?
    for (auto part : m_doing)
        canFullyAbort &= part->canAbort();

    return canFullyAbort;
}

auto NetJob::getFailedActions() -> QList<Net::Request*>
{
    QList<Net::Request*> failed;
    if (m_lunaDelegated) {
        for (auto* task : m_lunaBatchTasks) {
            if (task && task->getState() == Task::State::Failed)
                failed.push_back(task);
        }
        return failed;
    }
    for (auto index : m_failed) {
        if (auto* request = dynamic_cast<Net::Request*>(index.get()))
            failed.push_back(request);
    }
    return failed;
}

auto NetJob::getFailedFiles() -> QList<QString>
{
    QList<QString> failed;
    // A delegated batch is a Task, not a Request. Its individual requests
    // are returned by getFailedActions(); never cast the batch itself.
    for (auto* request : getFailedActions())
        failed.append(request->url().toString());
    return failed;
}

void NetJob::updateState()
{
    if (m_lunaDelegated) {
        const auto done = std::count_if(m_lunaBatchTasks.cbegin(), m_lunaBatchTasks.cend(), [](const auto* task) {
            return task && task->getState() == Task::State::Succeeded;
        });
        setProgress(done, m_lunaBatchTasks.size());
        setStatus(tr("Downloading %1 task(s) (%2 out of %1 are done)")
                      .arg(QString::number(m_lunaBatchTasks.size()), QString::number(done)));
        return;
    }
    setProgress(m_done.count(), totalSize());
    QString status = tr("Executing %1 task(s) (%2 out of %3 are done)")
                         .arg(QString::number(m_doing.count()), QString::number(m_done.count()), QString::number(totalSize()));

#if defined(LAUNCHER_APPLICATION)
    // Add BMCLAPI attribution if using BMCLAPI mirror
    if (APPLICATION_DYN) {
        int mirrorType = APPLICATION->settings()->get("DownloadMirrorType").toInt();
        if (mirrorType == MirrorDownload::BMCLAPI) {
            status += " | " + tr("Powered by BMCLAPI");
        }
    }
#endif

    setStatus(status);
}

bool NetJob::isOnline()
{
    // check some errors that are ussually associated with the lack of internet
    for (auto job : getFailedActions()) {
        auto err = job->error();
        if (err != QNetworkReply::HostNotFoundError && err != QNetworkReply::NetworkSessionFailedError) {
            return true;
        }
    }
    return false;
};

void NetJob::emitFailed(QString reason)
{
#if defined(LAUNCHER_APPLICATION)

    if (APPLICATION_DYN && !APPLICATION->isHeadless() && m_ask_retry &&
        m_manual_try < APPLICATION->settings()->get("NumberOfManualRetries").toInt() && isOnline()) {
        m_manual_try++;
        auto failed = getFailedActions();
        auto dialog = new NetworkJobFailedDialog(objectName(), m_try, m_done.size(), failed.size(), nullptr);
        dialog->setAttribute(Qt::WA_DeleteOnClose);

        for (const auto& request : failed) {
            dialog->addFailedRequest(request->url(), request->errorString());
        }

        const auto decision = connect(dialog, &QDialog::finished, this, [this, reason = std::move(reason)](int result) {
            if (!isRunning())
                return;
            if (result == QDialog::Accepted) {
                m_try = 0;
                executeNextSubTask();
            } else {
                ConcurrentTask::emitFailed(reason);
            }
        }, Qt::SingleShotConnection);

        // A retry prompt belongs to this run, even if the same job is restarted.
        const auto dismiss = [dialog, decision] {
            QObject::disconnect(decision);
            if (dialog->isVisible())
                dialog->reject();
        };
        connect(this, &Task::finished, dialog, dismiss);
        connect(this, &QObject::destroyed, dialog, dismiss);
        dialog->open();

        return;
    }
#endif

    ConcurrentTask::emitFailed(reason);
}

void NetJob::setAskRetry(bool askRetry)
{
    m_ask_retry = askRetry;
}
