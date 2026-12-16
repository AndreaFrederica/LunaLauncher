#include "net/PclDownloadBatchTask.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include "StringUtils.h"

#include "net/PclDownloadLibrary.h"
#include "net/TransferDiagnostics.h"
#if defined(LAUNCHER_APPLICATION)
#include "Application.h"
#include "settings/SettingsObject.h"
#endif

namespace Net {

PclDownloadBatchTask::PclDownloadBatchTask(QList<PclDownloadTask::Ptr> tasks) : Task(), m_tasks(std::move(tasks))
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
    connect(&m_progressTimer, &QTimer::timeout, this, &PclDownloadBatchTask::pollProgress);
}

void PclDownloadBatchTask::executeTask()
{
    m_done = false;
    m_recovering = false;
    m_cancelled = false;
    m_stopReason.clear();
    m_batchId = -1;
    m_lastDownloaded = 0;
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
    auto& library = PclDownloadLibrary::instance();
    if (!library.isLoaded() && !library.load()) {
        complete(false, library.errorString());
        return;
    }

    auto* bridge = library.bridge();
    if (!bridge) {
        complete(false, tr("PCL.Download event bridge is unavailable"));
        return;
    }
    connect(bridge, &PclDownloadBridge::taskEvent, this, &PclDownloadBatchTask::onNativeEvent);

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
        complete(false, tr("PCL.Download failed to start the batch"));
        return;
    }
    for (const auto& step : m_step_progress)
        step->transfer = QJsonObject{ { "engine", ".NET" }, { "route", "batch" }, { "activeChunks", 0 } };
    TransferDiagnostics::instance().record(".NET", "batch", files.size());
    qCInfo(taskDownloadLogC) << "Transfer .NET batch" << m_batchId << "files" << files.size();
    m_progressTimer.start(250);
    m_stallClock.start();
}

void PclDownloadBatchTask::onNativeEvent(int taskId, int eventType, qint64 downloaded, qint64 total, qint64 speed, int threads)
{
    Q_UNUSED(threads)
    Q_UNUSED(downloaded)
    Q_UNUSED(total)
    Q_UNUSED(speed)
    if (m_done || taskId != m_batchId)
        return;
    if (eventType == static_cast<int>(PclDownloadEvent::Progress)) {
        // Native progress events describe an individual file, not the batch.
        // Poll the complete file snapshot for consistent counts and total speed.
        return;
    }
    m_progressTimer.stop();
    m_stallClock.invalidate();
    pollProgress();
    if (m_done || taskId != m_batchId)
        return;
    const auto error = m_stopReason.isEmpty() ? PclDownloadLibrary::instance().taskErrorString(taskId) : m_stopReason;
    complete(m_stopReason.isEmpty() && eventType == static_cast<int>(PclDownloadEvent::Finished), error);
}

void PclDownloadBatchTask::pollProgress()
{
    if (m_done || m_batchId < 0)
        return;
    const auto detail = PclDownloadLibrary::instance().taskProgressDetailJson(m_batchId);
    if (detail.isEmpty())
        return;
    const auto doc = QJsonDocument::fromJson(detail);
    if (!doc.isObject())
        return;
    const auto object = doc.object();
    updateFiles(object.value("files").toArray());
}

void PclDownloadBatchTask::updateFiles(const QJsonArray& files)
{
    if (m_done || !isRunning())
        return;
    const auto batchId = m_batchId;
    qint64 downloaded = 0;
    qint64 speed = 0;
    int completed = 0;
    for (qsizetype i = 0; i < files.size() && i < m_tasks.size(); ++i) {
        const auto file = files.at(i).toObject();
        const auto current = qMax<qint64>(0, file.value("downloaded").toInteger());
        const auto total = file.value("totalSize").toInteger(-1);
        const int nativeState = file.value("state").toInt(-1);
        const auto& task = m_tasks.at(i);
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
        if (step.transfer.value("activeChunks").toInt() != chunks || step.current != current || step.total != total || step.state != state || step.transferRate != rate || step.status != status || step.details != details) {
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
        speed += rate;
        completed += state == TaskStepState::Succeeded;
    }
    if (downloaded != m_lastDownloaded) {
        m_lastDownloaded = downloaded;
        m_stallClock.restart();
    } else if (m_stopReason.isEmpty() && m_stallTimeoutMs > 0 && m_stallClock.isValid() && m_stallClock.elapsed() >= m_stallTimeoutMs) {
        m_stopReason = tr("PCL.Download received no data for %1 s").arg(m_stallTimeoutMs / 1000);
        m_progressTimer.stop();
        PclDownloadLibrary::instance().abortDownload(m_batchId);
        return;
    }
    setProgress(completed, m_tasks.size());
    if (!m_done && batchId == m_batchId)
        setTransferRate(speed);
}

void PclDownloadBatchTask::recoverNext(int index, const QString& error)
{
    while (index < m_tasks.size() && m_tasks.at(index)->isFinished())
        ++index;
    if (m_cancelled || index == m_tasks.size()) {
        complete(!m_cancelled, error);
        return;
    }
    const auto& task = m_tasks.at(index);
    auto& step = *m_step_progress.at(index);
    step.state = TaskStepState::Running;
    step.status = tr("Retrying with Qt");
    step.details.clear();
    step.transfer = QJsonObject{{"engine", "Qt"}, {"route", ".NET-batch"}};
    emit stepProgress(step);
    if (m_cancelled) {
        complete(false, m_stopReason);
        return;
    }
    const auto progress = connect(task.get(), &Task::progress, this, [this, index](qint64 current, qint64 total) {
        auto& row = *m_step_progress.at(index);
        row.current = current;
        row.total = total;
        row.transferRate = m_tasks.at(index)->getTransferRate();
        emit stepProgress(row);
    });
    connect(task.get(), &Task::finished, this, [this, index, error, progress]() {
        disconnect(progress);
        auto& row = *m_step_progress.at(index);
        row.state = m_tasks.at(index)->wasSuccessful() ? TaskStepState::Succeeded : TaskStepState::Failed;
        row.transferRate = 0;
        row.status = m_tasks.at(index)->wasSuccessful() ? tr("Downloaded") : tr("Download failed");
        row.details = m_tasks.at(index)->errorString();
        emit stepProgress(row);
        recoverNext(index + 1, error);
    }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    task->recoverBatchFile(error);
}

void PclDownloadBatchTask::complete(bool success, const QString& error)
{
    if (m_done)
        return;
    m_done = true;
    m_progressTimer.stop();
    disconnect(PclDownloadLibrary::instance().bridge(), nullptr, this, nullptr);
    if (!success && !m_cancelled && !m_recovering && APPLICATION_DYN &&
        APPLICATION->settings()->get("PclDownloadFallbackToQt").toBool()) {
        m_recovering = true;
        m_done = false;
        if (m_batchId >= 0) {
            PclDownloadLibrary::instance().releaseTask(m_batchId);
            m_batchId = -1;
        }
        recoverNext(0, error);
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
        PclDownloadLibrary::instance().releaseTask(completedId);
    }
    if (m_cancelled)
        emitAborted();
    else if (allSucceeded)
        emitSucceeded();
    else
        emitFailed(error.isEmpty() ? tr("PCL.Download batch failed") : error);
}

bool PclDownloadBatchTask::abort()
{
    if (m_done || !isRunning() || m_cancelled)
        return true;
    m_cancelled = true;
    m_stopReason = tr("PCL.Download batch aborted");
    if (m_recovering) {
        for (const auto& task : m_tasks)
            if (task->isRunning()) task->abort();
        return true;
    }
    m_progressTimer.stop();
    if (m_batchId >= 0)
        PclDownloadLibrary::instance().abortDownload(m_batchId);
    return true;
}

} // namespace Net
