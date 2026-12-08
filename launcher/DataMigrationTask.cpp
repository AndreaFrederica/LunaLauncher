// SPDX-FileCopyrightText: 2022 Sefa Eyeoglu <contact@scrumplex.net>
//
// SPDX-License-Identifier: GPL-3.0-only

#include "DataMigrationTask.h"

#include "FileSystem.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QTemporaryDir>

#include <QtConcurrent>

DataMigrationTask::DataMigrationTask(const QString& sourcePath, const QString& targetPath, Filter pathMatcher,
                                     QString legacyConfig, QString launcherConfig)
    : m_source(sourcePath), m_target(targetPath), m_matcher(std::move(pathMatcher)),
      m_legacyConfig(std::move(legacyConfig)), m_launcherConfig(std::move(launcherConfig))
{
    setAbortable(true);
}

DataMigrationTask::DataMigrationTask(QList<CopyLocation> locations, std::function<QString()> finish)
    : m_locations(std::move(locations)), m_finish(std::move(finish))
{
}

QString DataMigrationTask::copyLocations() const
{
    for (const auto& location : m_locations) {
        if (!location.instances) {
            FS::copy copy(location.source, location.target);
            copy.skipExisting(true);
            if (!copy())
                return tr("Could not copy %1.").arg(copy.failed().constFirst());
            continue;
        }

        // Publish each instance only once its complete directory is ready.
        // On retry, existing instances can be skipped as a whole.
        QDir target(location.target);
        if (!target.mkpath("."))
            return tr("Could not create %1.").arg(location.target);
        for (const auto& entry : QDir(location.source).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (entry.fileName() == ".tmp" || !QFileInfo(entry.filePath(), "instance.cfg").isFile())
                continue;
            const auto destination = target.filePath(entry.fileName());
            const QFileInfo existing(destination);
            if (existing.exists() || existing.isSymLink())
                continue;
            if (!target.mkpath(".tmp"))
                return tr("Could not create an instance staging directory in %1.").arg(location.target);
            QTemporaryDir staging(target.filePath(".tmp/luna-import-XXXXXX"));
            if (!staging.isValid())
                return tr("Could not stage an instance in %1.").arg(location.target);
            FS::copy copyInstance(entry.filePath(), staging.path());
            if (!copyInstance.skipExisting(true)())
                return tr("Could not copy %1.").arg(copyInstance.failed().constFirst());
            if (!target.rename(staging.path(), destination))
                return tr("Could not move the copied instance to %1.").arg(destination);
            staging.setAutoRemove(false);
        }
        const auto groups = QDir(location.source).filePath("instgroups.json");
        const auto destination = target.filePath("instgroups.json");
        if (QFileInfo::exists(groups) && !QFileInfo::exists(destination) && !QFile::copy(groups, destination))
            return tr("Could not copy %1.").arg(destination);
    }
    return {};
}

DataMigrationTask::~DataMigrationTask()
{
    auto copying = CopyState::Copying;
    m_copyState.compare_exchange_strong(copying, CopyState::Cancelled);
    m_watcher.waitForFinished();
}

bool DataMigrationTask::abort()
{
    auto copying = CopyState::Copying;
    if (!isRunning() || !m_copyState.compare_exchange_strong(copying, CopyState::Cancelled))
        return false;
    setAbortable(false);
    setStatus(tr("Cancelling migration…"));
    return true;
}

QString DataMigrationTask::stageFile(const QString& from, const QString& stagedPath, const QString& destination, QByteArray& buffer) const
{
    QFile input(from);
    QFile output(stagedPath);
    if (!input.open(QIODevice::ReadOnly))
        return tr("Could not read %1: %2").arg(input.fileName(), input.errorString());
    if (!QDir().mkpath(QFileInfo(output).path()))
        return tr("Could not create a directory for %1.").arg(destination);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return tr("Could not create %1: %2").arg(destination, output.errorString());
    // A running launcher can append to its log while it is being copied.
    qint64 remaining = input.size();
    while (remaining > 0) {
        if (m_copyState == CopyState::Cancelled)
            return {};
        auto read = input.read(buffer.data(), qMin<qint64>(buffer.size(), remaining));
        if (read <= 0)
            return tr("Could not read %1: %2").arg(input.fileName(), read < 0 ? input.errorString() : tr("Unexpected end of file"));
        if (output.write(buffer.constData(), read) != read)
            return tr("Could not write %1: %2").arg(destination, output.errorString());
        remaining -= read;
    }
    if (!output.flush())
        return tr("Could not write %1: %2").arg(destination, output.errorString());
    output.setFileTime(input.fileTime(QFileDevice::FileModificationTime), QFileDevice::FileModificationTime);
    output.close();
    if (!output.setPermissions(input.permissions()))
        return tr("Could not set permissions on %1: %2").arg(destination, output.errorString());
    return {};
}

QString DataMigrationTask::publishStaged(QDir& staged, const QDir& target, const QString& relative, QStringList& published) const
{
    if (m_copyState == CopyState::Cancelled)
        return {};
    const auto from = staged.filePath(relative);
    const auto to = target.filePath(relative);
    const QFileInfo existing(to);
    if (!existing.exists() && !existing.isSymLink()) {
        if (!staged.rename(from, to))
            return tr("Could not move the staged data to %1.").arg(to);
        published.append(relative);
        return {};
    }
    if (!existing.isSymLink() && !existing.isJunction() && existing.isDir() && QFileInfo(from).isDir()) {
        for (const auto& child : QDir(from).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
            auto error = publishStaged(staged, target, relative + '/' + child, published);
            if (!error.isEmpty() || m_copyState == CopyState::Cancelled)
                return error;
        }
        return {};
    }
    if (!m_launcherConfig.isEmpty() && relative.startsWith("logs/") && existing.isFile() && QFileInfo(from).isFile())
        return {}; // Keep the destination launcher's own log.
    return tr("The migration destination already exists: %1").arg(to);
}

QString DataMigrationTask::copyFiltered()
{
    const QDir source(QDir(m_source).canonicalPath());
    QDir target(QDir(m_target).canonicalPath());
    if (!QFileInfo(m_source).isDir() || !QFileInfo(m_target).isDir())
        return tr("Migration requires existing directories: %1 and %2.").arg(m_source, m_target);
    const auto contains = [](const QDir& parent, const QDir& child) {
        const auto relative = parent.relativeFilePath(child.path());
        return !QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../");
    };
    if (contains(source, target) || contains(target, source))
        return tr("Migration directories overlap: %1 and %2.").arg(source.path(), target.path());

    QStringList files;
    QDirIterator entries(source.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        if (m_copyState == CopyState::Cancelled)
            return {};
        const auto relative = source.relativeFilePath(entries.next());
        if (m_matcher && !m_matcher(relative))
            continue;
        const QFileInfo existing(target.filePath(relative));
        if (existing.exists() || existing.isSymLink()) {
            if (!m_launcherConfig.isEmpty() && relative.startsWith("logs/") && existing.isFile())
                continue;
            return tr("The migration destination already exists: %1").arg(existing.filePath());
        }
        files.append(relative);
    }

    QTemporaryDir staging(target.filePath(".luna-migration-XXXXXX"));
    if (!staging.isValid())
        return tr("Could not stage the migration in %1: %2").arg(target.path(), staging.errorString());
    QDir staged(staging.path());
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    QElapsedTimer progressTimer;
    progressTimer.start();
    for (qsizetype i = 0; i < files.size(); ++i) {
        if (m_copyState == CopyState::Cancelled)
            return {};
        const auto relative = files.at(i);
        if (!i || progressTimer.elapsed() >= 100) {
            QMetaObject::invokeMethod(this, [this, relative, i, total = files.size()] {
                if (isRunning() && m_copyState == CopyState::Copying) {
                    setProgress(i, total);
                    setStatus(tr("Copying %1…").arg(relative));
                }
            }, Qt::QueuedConnection);
            progressTimer.restart();
        }
        const auto error = stageFile(source.filePath(relative), staged.filePath(relative), target.filePath(relative), buffer);
        if (!error.isEmpty())
            return error;
    }

    if (!m_launcherConfig.isEmpty() && !QFileInfo(staged.filePath(m_launcherConfig)).isFile()) {
        if (!staged.rename(m_legacyConfig, m_launcherConfig))
            return tr("Could not prepare %1 from %2.").arg(m_launcherConfig, source.filePath(m_legacyConfig));
    }

    // Publish whole subtrees with same-volume renames. Merge only where the
    // destination already has a directory (e.g. the running launcher's logs).
    QStringList published;
    auto roots = staged.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    if (roots.removeOne(m_launcherConfig))
        roots.append(m_launcherConfig);
    QString error;
    for (const auto& relative : roots) {
        error = publishStaged(staged, target, relative, published);
        if (!error.isEmpty() || m_copyState == CopyState::Cancelled)
            break;
    }
    auto copying = CopyState::Copying;
    if (error.isEmpty() && m_copyState.compare_exchange_strong(copying, CopyState::Finished))
        return {};
    for (auto it = published.crbegin(); it != published.crend(); ++it) {
        if (!target.rename(target.filePath(*it), staged.filePath(*it)))
            error += tr("\nCould not roll back %1.").arg(target.filePath(*it));
    }
    return error;
}

void DataMigrationTask::executeTask()
{
    if (!m_finish) {
        m_copyState = CopyState::Copying;
        setAbortable(true);
    }
    setStatus(m_finish ? tr("Copying launcher data…") : tr("Scanning files..."));
    connect(&m_watcher, &QFutureWatcher<QString>::finished, this, [this] {
        auto error = m_watcher.result();
        const bool cancelled = m_copyState.exchange(CopyState::Finished) == CopyState::Cancelled;
        if (error.isEmpty() && m_finish)
            error = m_finish();
        if (!error.isEmpty())
            emitFailed(error);
        else if (cancelled)
            emitAborted();
        else
            emitSucceeded();
    }, Qt::SingleShotConnection);
    m_watcher.setFuture(QtConcurrent::run([this] { return m_finish ? copyLocations() : copyFiltered(); }));
}
