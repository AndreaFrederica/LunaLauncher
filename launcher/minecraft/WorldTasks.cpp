#include "WorldTasks.h"

#include <QDirIterator>
#include <QtConcurrent/QtConcurrentRun>
#include <utility>

#include "FileSystem.h"
#include "WorldList.h"
#include "api/InstanceCollaboration.h"
#include "archive/ExtractZipTask.h"
#include "ui/ClassicInstanceAccess.h"

WorldTask::WorldTask(WorldList* worlds, QFileInfo source, Operation operation, QString name)
    : m_worlds(worlds), m_source(std::move(source)), m_operation(operation), m_name(std::move(name))
{
    setObjectName(m_source.fileName());
    setAbortable(true);
}

WorldTask::~WorldTask()
{
    // Workers access only task-owned storage. Keep staging and the write lease alive until all I/O stops.
    abort();
    m_worker.waitForFinished();
    m_extract.reset();
}

bool WorldTask::abort()
{
    if (!isRunning())
        return false;
    auto expected = Phase::Working;
    if (!m_phase.compare_exchange_strong(expected, Phase::Cancelled))
        return expected == Phase::Cancelled;
    if (m_extract && m_extract->isRunning())
        m_extract->abort();
    return true;
}

void WorldTask::executeTask()
{
    m_phase = Phase::Working;
    m_extract.reset();
    m_offset.clear();
    setAbortable(true);
    setStatus(m_operation == Operation::Delete   ? tr("Deleting world...")
              : m_operation == Operation::Rename ? tr("Renaming world...")
              : m_operation == Operation::Copy   ? tr("Copying world...")
                                                 : tr("Importing world..."));
    setDetails(m_source.fileName());
    setProgress(0, 0);
    if (!m_worlds || !(m_access = m_worlds->acquireWrite())) {
        finish(tr("Instance unavailable or locked by another session."));
        return;
    }
    m_instanceId = m_worlds->instanceId();
    m_root = m_worlds->dir().absolutePath();
    m_worker.disconnect(this);
    connect(&m_worker, &QFutureWatcher<QString>::finished, this, &WorldTask::prepared);
    m_worker.setFuture(QtConcurrent::run([this]() -> QString {
        const QFileInfo source(m_source.absoluteFilePath());
        if (m_phase == Phase::Cancelled)
            return {};
        if (m_operation != Operation::Install &&
            (!source.isDir() || source.absolutePath() != m_root || source.birthTime() != m_source.birthTime()))
            return tr("The selected world changed before the operation started.");
        World world(source);
        if (!world.isValid())
            return tr("Invalid or missing world.");
        if (m_operation == Operation::Delete || m_operation == Operation::Rename) {
            auto expected = Phase::Working;
            if (!m_phase.compare_exchange_strong(expected, Phase::Committing))
                return {};
            if (m_operation == Operation::Rename)
                return world.rename(m_name) ? QString() : tr("Failed to rename world.");
            return world.destroy() ? QString() : tr("Failed to delete world.");
        }
        const auto root = QFileInfo(m_root).canonicalFilePath();
        const auto from = source.canonicalFilePath();
        if (root.isEmpty() || from.isEmpty() || (source.isDir() && (root == from || root.startsWith(from + '/'))))
            return tr("Invalid or overlapping world directories.");
        m_stage = std::make_unique<QTemporaryDir>(QDir(root).filePath(".world-XXXXXX"));
        if (!m_stage->isValid())
            return m_stage->errorString();
        m_incoming = m_stage->filePath("incoming");
        if (!QDir().mkdir(m_incoming))
            return tr("Cannot create staging directory.");
        if (source.isFile()) {
            m_offset = world.containerOffsetPath();
            return {};
        }
        QDir base(from);
        QDirIterator it(from, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (it.hasNext() && m_phase == Phase::Working) {
            const auto path = it.next();
            const auto relative = base.relativeFilePath(path);
            const auto target = QDir(m_incoming).filePath(relative);
            const auto info = it.fileInfo();
            if (info.isSymLink() || info.isJunction() ||
                (info.isDir() ? !QDir().mkpath(target) : !info.isFile() || !QFile::copy(path, target)))
                return tr("Cannot copy world entry: %1").arg(relative);
        }
        return {};
    }));
}

void WorldTask::prepared()
{
    const auto error = m_worker.result();
    if (!error.isEmpty() || m_phase != Phase::Working || !m_worlds) {
        finish(error);
        return;
    }
    if (m_source.isDir()) {
        validate();
        return;
    }
    m_extract = std::make_unique<MMCZip::ExtractZipTask>(m_source.absoluteFilePath(), QDir(m_incoming), m_offset);
    connect(m_extract.get(), &Task::progress, this, &WorldTask::setProgress);
    connect(m_extract.get(), &Task::details, this, &WorldTask::setDetails);
    connect(m_extract.get(), &Task::failed, this, &WorldTask::finish);
    connect(m_extract.get(), &Task::aborted, this, [this] {
        m_phase = Phase::Cancelled;
        finish();
    });
    connect(m_extract.get(), &Task::succeeded, this, &WorldTask::validate);
    m_extract->start();
}

void WorldTask::validate()
{
    m_worker.disconnect(this);
    connect(&m_worker, &QFutureWatcher<QString>::finished, this, &WorldTask::publish);
    m_worker.setFuture(QtConcurrent::run([this]() -> QString {
        if (m_phase == Phase::Cancelled)
            return {};
        World incoming{ QFileInfo(m_incoming) };
        if (!incoming.isValid())
            return tr("The staged world is invalid.");
        if (m_operation == Operation::Copy && incoming.name() != m_name) {
            if (!incoming.rename(m_name))
                return tr("Failed to rename the copy.");
            m_incoming = incoming.container().absoluteFilePath();
        }
        m_name = incoming.name();
        return {};
    }));
}

void WorldTask::publish()
{
    const auto error = m_worker.result();
    if (!error.isEmpty() || !m_worlds || m_phase == Phase::Cancelled) {
        finish(error);
        return;
    }
    // Serialize name allocation and publication on the model thread, including simultaneous imports.
    m_phase = Phase::Committing;
    const auto folder = FS::DirNameFromString(m_name, m_root);
    if (folder.isEmpty() || folder == "." || folder == ".." || !QDir().rename(m_incoming, QDir(m_root).filePath(folder))) {
        finish(tr("Cannot install world into %1.").arg(m_root));
        return;
    }
    finish();
}

void WorldTask::finish(QString error)
{
    if (!m_stage) {
        complete(error);
        return;
    }
    // Failed or cancelled staging can contain thousands of files. Drain cleanup
    // before signalling completion, without doing the recursive removal in the UI.
    m_worker.disconnect(this);
    connect(&m_worker, &QFutureWatcher<QString>::finished, this, [this] { complete(m_worker.result()); });
    m_worker.setFuture(QtConcurrent::run([this, error] {
        m_stage.reset();
        return error;
    }));
}

void WorldTask::complete(const QString& error)
{
    // Report committed disk changes even if the page (or model) was closed during I/O.
    const bool committed = m_phase == Phase::Committing && error.isEmpty();
    if (committed)
        InstanceCollaboration::instance().notify(m_instanceId, { "worlds" });
    if (m_worlds && m_phase == Phase::Committing) {
        m_worlds->refreshAsync();
        if (committed)
            emit m_worlds->changed();
    }
    m_access.reset();
    if (m_phase == Phase::Cancelled) {
        emitAborted();
    } else if (!committed) {
        emitFailed(tr("%1: %2").arg(m_source.fileName(), error.isEmpty() ? tr("World list unavailable.") : error));
    } else {
        setProgress(1, 1);
        emitSucceeded();
    }
}
