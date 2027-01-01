#include "net/LunaDownloadBatchTask.h"
#include <algorithm>

#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include "StringUtils.h"

#include "net/LunaDownloadLibrary.h"
#include "net/TransferDiagnostics.h"
#if defined(LAUNCHER_APPLICATION)
#include "Application.h"
#include "settings/SettingsObject.h"
#endif

namespace Net {

LunaDownloadBatchTask::LunaDownloadBatchTask(QList<LunaDownloadTask::Ptr> tasks) : Task(), m_tasks(std::move(tasks))
{
    setObjectName(tr("Downloading files"));
    for (const auto& task : m_tasks) {
        auto step = std::make_shared<TaskStepProgress>(task->getUid());
        step->label = QFileInfo(task->targetPath()).fileName();
        step->progressUnit = "bytes";
        step->status = tr("Waiting to download");
        m_step_progress.append(step);
    }
    setProgress(0, m_tasks.size());
    connect(&m_progressTimer, &QTimer::timeout, this, &LunaDownloadBatchTask::pollProgress);
}

void LunaDownloadBatchTask::executeTask()
{
    m_done = false;
    m_recovering = false;
    m_pending.clear();
    m_active.clear();
    m_cancelled = false;
    m_stopReason.clear();
    m_batchId = -1;
    m_lastDownloaded = 0;
    // NetJob restarts the batch object on manual Retry. Keep committed siblings.
    if (std::any_of(m_tasks.cbegin(), m_tasks.cend(), [](const auto& task) { return task->isFinished(); })) {
        m_recovering = true;
        auto* settings = APPLICATION->settings();
        m_retryLimit = qBound(0, settings->get("NetworkRetryLimit").toInt(), 99);
        m_parallel = qMax(1, settings->get("NumberOfConcurrentDownloads").toInt());
        for (int i = 0; i < m_tasks.size(); ++i) {
            const auto& task = m_tasks.at(i);
            if (task->wasSuccessful() && QFileInfo::exists(task->targetPath()))
                continue;
            m_step_progress.at(i)->state = TaskStepState::Waiting;
            m_pending.enqueue({i, 0, tr("Retrying incomplete download")});
        }
        setProgress(m_tasks.size() - m_pending.size(), m_tasks.size());
        scheduleRecovery();
        return;
    }
    for (const auto& task : m_tasks)
        task->startBatchProxy();
    for (const auto& step : m_step_progress) {
        step->state = TaskStepState::Waiting;
        step->current = 0;
        step->total = -1;
        step->transferRate = 0;
        step->status = tr("Waiting to download");
        step->details.clear();
        step->transfer = {};
    }
    setProgress(0, m_tasks.size());
    setStatus(tr("Downloading files"));
    setDetails({});
    m_stallTimeoutMs = 60000;
#if defined(LAUNCHER_APPLICATION)
    if (APPLICATION_DYN) {
        const auto configuredTimeout = APPLICATION->settings()->get("RequestTimeout").toInt();
        m_stallTimeoutMs = configuredTimeout <= 0 ? 0 : qMax(5, configuredTimeout) * 1000;
    }
#endif
    auto& library = LunaDownloadLibrary::instance();
    if (!library.isLoaded() && !library.load()) {
        complete(false, library.errorString());
        return;
    }

    auto* bridge = library.bridge();
    if (!bridge) {
        complete(false, tr("Luna.Download event bridge is unavailable"));
        return;
    }
    connect(bridge, &LunaDownloadBridge::taskEvent, this, &LunaDownloadBatchTask::onNativeEvent);

    QJsonArray files;
    for (const auto& task : m_tasks) {
        files.append(task->fileDescriptor());
    }
    if (!m_stopReason.isEmpty()) {
        complete(false, m_stopReason);
        return;
    }
    m_batchId = library.startDownload(files);
    if (m_batchId < 0) {
        complete(false, tr("Luna.Download failed to start the batch"));
        return;
    }
    for (const auto& step : m_step_progress)
        step->transfer = QJsonObject{ { "engine", ".NET" }, { "route", "batch" }, { "activeChunks", 0 } };
    TransferDiagnostics::instance().record(".NET", "batch", files.size());
    qCInfo(taskDownloadLogC) << "Transfer .NET batch" << m_batchId << "files" << files.size();
    m_progressTimer.start(250);
    m_rateClock.start();
    m_samples.clear();
    m_samples.enqueue({0, 0});
    m_stallClock.start();
}

void LunaDownloadBatchTask::onNativeEvent(int taskId, int eventType, qint64 downloaded, qint64 total, qint64 speed, int threads)
{
    Q_UNUSED(threads)
    Q_UNUSED(downloaded)
    Q_UNUSED(total)
    Q_UNUSED(speed)
    if (m_done || taskId != m_batchId)
        return;
    if (eventType == static_cast<int>(LunaDownloadEvent::Progress)) {
        // Native progress events describe an individual file, not the batch.
        // Poll the complete file snapshot for consistent counts and total speed.
        return;
    }
    m_progressTimer.stop();
    m_stallClock.invalidate();
    pollProgress();
    if (m_done || taskId != m_batchId)
        return;
    const auto error = m_stopReason.isEmpty() ? LunaDownloadLibrary::instance().taskErrorString(taskId) : m_stopReason;
    complete(m_stopReason.isEmpty() && eventType == static_cast<int>(LunaDownloadEvent::Finished), error);
}

void LunaDownloadBatchTask::pollProgress()
{
    if (m_done || m_batchId < 0)
        return;
    const auto detail = LunaDownloadLibrary::instance().taskProgressDetailJson(m_batchId);
    if (detail.isEmpty())
        return;
    const auto doc = QJsonDocument::fromJson(detail);
    if (!doc.isObject())
        return;
    const auto object = doc.object();
    updateFiles(object.value("files").toArray());
}

void LunaDownloadBatchTask::updateFiles(const QJsonArray& files)
{
    if (m_done || !isRunning())
        return;
    const auto batchId = m_batchId;
    qint64 downloaded = 0;
    qint64 transferred = 0;
    int completed = 0;
    for (qsizetype i = 0; i < files.size() && i < m_tasks.size(); ++i) {
        const auto file = files.at(i).toObject();
        const auto current = qMax<qint64>(0, file.value("downloaded").toInteger());
        const auto total = file.value("totalSize").toInteger(-1);
        const int nativeState = file.value("state").toInt(-1);
        const auto& task = m_tasks.at(i);
        if (nativeState == 6)
            task->recordNativeError(file);
        // Validate each finished file before marking it successful. When one
        // download fails, keep successful files out of the manual recovery list.
        if (!m_cancelled && !task->isFinished() && (nativeState == 5 || (nativeState == 6 && !m_stallClock.isValid())))
            task->recordSourceStatus(file);
        // Keep final HTTP refusals on their own file. Transport failures
        // remain eligible for the configured Qt fallback after native release.
        if (!m_cancelled && nativeState == 6 && !m_stallClock.isValid() && !task->isFinished()) {
            const int code = task->replyStatusCode();
            if (code == 401 || code == 403 || code == 404 || code == 429)
                task->failBatchProxy(tr("HTTP %1").arg(code));
        }
        if (!m_cancelled && nativeState == 5 && !task->isFinished())
            task->finishBatchProxy();
        if (m_done || batchId != m_batchId)
            return;
        auto& step = *m_step_progress.at(i);
        const auto state = task->isFinished() ? (task->wasSuccessful() ? TaskStepState::Succeeded : TaskStepState::Failed) :
            nativeState == 6 ? TaskStepState::Failed : nativeState > 0 ? TaskStepState::Running : TaskStepState::Waiting;
        const auto rate = state == TaskStepState::Running ? qMax<qint64>(0, file.value("speed").toInteger()) : 0;
        const auto status = state == TaskStepState::Succeeded ? tr("Downloaded") :
            state == TaskStepState::Failed ? tr("Download failed") : state == TaskStepState::Waiting ? tr("Waiting to download") :
            nativeState == 1 ? tr("Connecting") : nativeState == 4 ? tr("Verifying file") : tr("Downloading");
        const auto details = state == TaskStepState::Failed ? task->errorString() :
            tr("%1 / %2").arg(StringUtils::humanReadableFileSize(current), total > 0 ? StringUtils::humanReadableFileSize(total) : tr("Size unknown"));
        const int chunks = state == TaskStepState::Running ? qMax(0, file.value("threads").toInt()) : 0;
        const auto segments = state == TaskStepState::Running ? file.value("segments") : QJsonValue(QJsonValue::Undefined);
        if (step.transfer.value("segments") != segments || step.transfer.value("activeChunks").toInt() != chunks || step.current != current || step.total != total || step.state != state || step.transferRate != rate || step.status != status || step.details != details) {
            step.transfer.insert("segments", segments);
            step.transfer.insert("activeChunks", chunks);
            step.current = current;
            step.total = total;
            step.state = state;
            step.transferRate = rate;
            step.status = status;
            step.details = details;
            emit stepProgress(step);
            if (m_done || batchId != m_batchId)
                return;
        }
        task->setProgress(current, total);
        if (m_done || batchId != m_batchId)
            return;
        task->setTransferRate(rate);
        if (m_done || batchId != m_batchId)
            return;
        downloaded += current;
        transferred += file.value("transferred").toInteger(current);
        completed += state == TaskStepState::Succeeded;
    }
    if (downloaded != m_lastDownloaded) {
        m_lastDownloaded = downloaded;
        m_stallClock.restart();
    } else if (m_stopReason.isEmpty() && m_stallTimeoutMs > 0 && m_stallClock.isValid() && m_stallClock.elapsed() >= m_stallTimeoutMs) {
        m_stopReason = tr("Luna.Download received no data for %1 s").arg(m_stallTimeoutMs / 1000);
        m_progressTimer.stop();
        LunaDownloadLibrary::instance().abortDownload(m_batchId);
        return;
    }
    setProgress(completed, m_tasks.size());
    if (!m_done && batchId == m_batchId && m_rateClock.isValid()) {
        // Count transfers that finished between two polls as well as active files.
        const auto now = m_rateClock.elapsed();
        while (m_samples.size() > 1 && (m_samples.size() > 4 || now - m_samples.head().first > 1150))
            m_samples.dequeue();
        const auto [time, bytes] = m_samples.head();
        m_samples.enqueue({now, transferred});
        setTransferRate((transferred - bytes) * 1000 / qMax<qint64>(1, now - time));
    }
}

void LunaDownloadBatchTask::scheduleRecovery()
{
    while (!m_cancelled && !m_pending.isEmpty() && m_active.size() < m_parallel)
        startRecovery(m_pending.dequeue());
    if (m_active.isEmpty())
        complete(!m_cancelled, m_stopReason);
}

void LunaDownloadBatchTask::startRecovery(Recovery item)
{
    const int index = item.index;
    const auto& task = m_tasks.at(index);
    const bool qt = item.attempt > m_retryLimit;
    auto& step = *m_step_progress.at(index);
    step.state = TaskStepState::Running;
    if (qt) step.current = 0;
    step.transferRate = 0;
    step.status = qt ? tr("Retrying with Qt after %1 retries").arg(m_retryLimit)
        : item.attempt == 0 ? tr("Resuming with .NET")
        : tr(".NET retry %1/%2").arg(item.attempt).arg(m_retryLimit);
    step.details = item.reason;
    step.transfer = QJsonObject{{"engine", qt ? "Qt" : ".NET"}, {"route", qt ? ".NET-batch" : "file"}};
    qCInfo(taskDownloadLogC) << task->getUid() << step.status << item.reason;
    m_active.insert(index);
    const auto refresh = [this, index](qint64 current, qint64 total) {
        auto& row = *m_step_progress.at(index);
        row.current = current;
        row.total = total;
        row.transferRate = m_tasks.at(index)->getTransferRate();
        const auto transfer = m_tasks.at(index)->property("transfer").toJsonObject();
        row.transfer.insert("segments", transfer.value("segments"));
        row.transfer.insert("activeChunks", transfer.value("activeChunks"));
        qint64 rate = 0;
        for (int active : std::as_const(m_active))
            rate += m_step_progress.at(active)->transferRate;
        setTransferRate(rate);
        emit stepProgress(row);
    };
    const auto progress = connect(task.get(), &Task::progress, this, refresh);
    const auto rateChanged = connect(task.get(), &Task::transferRate, this, [this, index, refresh](qint64) {
        const auto& file = m_tasks.at(index);
        refresh(file->getProgress(), file->getTotalProgress());
    });
    connect(task.get(), &Task::finished, this, [this, item, qt, progress, rateChanged]() {
        disconnect(progress);
        disconnect(rateChanged);
        const auto& file = m_tasks.at(item.index);
        m_active.remove(item.index);
        auto& row = *m_step_progress.at(item.index);
        row.transferRate = 0;
        row.transfer.remove("segments");
        row.transfer.remove("activeChunks");
        const int code = file->replyStatusCode();
        const bool terminal = code == 401 || code == 403 || code == 404 || code == 429;
        if (!m_cancelled && !qt && !file->wasSuccessful() && !terminal &&
            (item.attempt < m_retryLimit || APPLICATION->settings()->get("LunaDownloadFallbackToQt").toBool())) {
            const auto reason = !file->errorString().isEmpty() ? file->errorString() :
                code >= 400 ? tr("HTTP %1").arg(code) :
                file->error() == QNetworkReply::TimeoutError ? tr("Transfer timed out") : tr("Native transfer failed");
            m_pending.enqueue({item.index, item.attempt + 1, reason});
            row.state = TaskStepState::Waiting;
            row.status = tr("Waiting to retry");
            row.details = reason;
        } else {
            row.state = file->wasSuccessful() ? TaskStepState::Succeeded : TaskStepState::Failed;
            row.status = file->wasSuccessful() ? tr("Downloaded") : tr("Download failed");
            row.details = file->errorString();
        }
        emit stepProgress(row);
        setProgress(m_tasks.size() - m_pending.size() - m_active.size(), m_tasks.size());
        scheduleRecovery();
    }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    task->recoverBatchFile(qt, item.attempt);
    emit stepProgress(step);
}

void LunaDownloadBatchTask::complete(bool success, const QString& error)
{
    if (m_done)
        return;
    m_done = true;
    m_progressTimer.stop();
    if (auto* bridge = LunaDownloadLibrary::instance().bridge())
        disconnect(bridge, nullptr, this, nullptr);
    if (!success && !m_cancelled && !m_recovering && APPLICATION_DYN) {
        // The native callback has stopped all writes. Never restart a committed file.
        m_recovering = true;
        m_done = false;
        const bool started = m_batchId >= 0;
        if (started) {
            LunaDownloadLibrary::instance().releaseTask(m_batchId);
            m_batchId = -1;
        }
        auto* settings = APPLICATION->settings();
        m_retryLimit = qBound(0, settings->get("NetworkRetryLimit").toInt(), 99);
        m_parallel = qMax(1, settings->get("NumberOfConcurrentDownloads").toInt());
        const bool allowQt = settings->get("LunaDownloadFallbackToQt").toBool();
        const auto reason = !m_stopReason.isEmpty() ? m_stopReason :
            started ? tr("Native batch interrupted") : tr("Native batch could not start");
        m_stopReason = error.isEmpty() ? reason : error;
        for (int i = 0; i < m_tasks.size(); ++i) {
            auto& row = *m_step_progress.at(i);
            const auto& file = m_tasks.at(i);
            if (file->isFinished())
                continue;
            // Queued siblings have not consumed a single attempt yet.
            const int attempt = started && row.state == TaskStepState::Waiting ? 0 : 1;
            if (attempt > m_retryLimit && !allowQt) {
                file->failBatchProxy(m_stopReason);
                continue;
            }
            const int code = file->replyStatusCode();
            const auto fileReason = !file->errorString().isEmpty() ? file->errorString() :
                code >= 400 ? tr("HTTP %1").arg(code) : reason;
            m_pending.enqueue({i, attempt, fileReason});
            row.state = TaskStepState::Waiting;
            row.status = tr("Waiting to retry");
            row.details = fileReason;
            row.transferRate = 0;
        row.transfer.remove("segments");
        row.transfer.remove("activeChunks");
            row.transfer = {};
        }
        if (m_stopReason == reason) {
            for (const auto& task : m_tasks) {
                if (!task->errorString().isEmpty()) {
                    m_stopReason = task->errorString();
                    break;
                }
            }
        }
        qCWarning(taskDownloadLogC) << m_stopReason << "remaining" << m_pending.size() << "retry limit" << m_retryLimit;
        scheduleRecovery();
        return;
    }
    bool allSucceeded = success;
    for (qsizetype i = 0; i < m_tasks.size(); ++i) {
        const auto& task = m_tasks.at(i);
        // updateFiles may already have validated and committed this file.
        if (!task->isFinished()) {
            if (m_cancelled)
                task->abort();
            if (success)
                task->finishBatchProxy();
            else
                task->failBatchProxy(error);
        }
        allSucceeded = allSucceeded && task->wasSuccessful();
        auto& step = *m_step_progress.at(i);
        step.state = task->wasSuccessful() ? TaskStepState::Succeeded : TaskStepState::Failed;
        step.transferRate = 0;
        if (!step.transfer.isEmpty()) step.transfer.insert("activeChunks", 0);
        step.status = task->wasSuccessful() ? tr("Downloaded") : m_cancelled ? tr("Download aborted") : tr("Download failed");
        if (!task->wasSuccessful()) step.details = task->errorString();
        emit stepProgress(step);
    }
    if (m_batchId >= 0) {
        qCInfo(taskDownloadLogC) << "Transfer .NET batch" << m_batchId
                                << (m_cancelled ? "cancelled" : allSucceeded ? "succeeded" : "failed");
        const auto completedId = m_batchId;
        m_batchId = -1;
        LunaDownloadLibrary::instance().releaseTask(completedId);
    }
    if (m_cancelled)
        emitAborted();
    else if (allSucceeded)
        emitSucceeded();
    else
        emitFailed(error.isEmpty() ? tr("Luna.Download batch failed") : error);
}

bool LunaDownloadBatchTask::abort()
{
    if (m_done || !isRunning() || m_cancelled)
        return true;
    m_cancelled = true;
    m_stopReason = tr("Luna.Download batch aborted");
    if (m_recovering) {
        for (const auto& task : m_tasks)
            if (task->isRunning()) task->abort();
        return true;
    }
    m_progressTimer.stop();
    if (m_batchId >= 0)
        LunaDownloadLibrary::instance().abortDownload(m_batchId);
    return true;
}

} // namespace Net
