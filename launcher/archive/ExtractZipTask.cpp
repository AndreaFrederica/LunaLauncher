// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2025 Trial97 <alexandru.tripon97@gmail.com>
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
 */
#include "ExtractZipTask.h"
#include <QtConcurrent>
#include <QSet>
#include <mutex>
#include "FileOperationPool.h"
#include <QElapsedTimer>
#include <QVariantMap>
#include "FileSystem.h"
#include "archive/ArchiveReader.h"
#include "archive/ArchiveWriter.h"

namespace MMCZip {

ExtractZipTask::~ExtractZipTask()
{
    abort();
    m_zipFuture.waitForFinished();
}

void ExtractZipTask::executeTask()
{
    m_phase.store(Phase::Running);
    setAbortable(true);
    setStatus(tr("Scanning archive files"));
    setProperty("fileActivity", QVariantMap{ { "kind", "extract" } });
    m_zipFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this] {
        auto result = extractZip();
        finishIO();
        return result;
    });
    connect(&m_zipWatcher, &QFutureWatcher<Result<>>::finished, this, &ExtractZipTask::finish, Qt::UniqueConnection);
    m_zipWatcher.setFuture(m_zipFuture);
}

auto ExtractZipTask::extractZip() -> Result<>
{
    // A subdirectory such as "jdk" must not also match "jdk-old".
    auto prefix = QDir::fromNativeSeparators(m_subdirectory);
    if (!prefix.isEmpty() && !prefix.endsWith('/'))
        prefix += '/';
    auto target = m_outputDir.absolutePath();
    auto target_top_dir = QUrl::fromLocalFile(target);

    QStringList extracted;

    qDebug() << "Extracting subdir" << m_subdirectory << "from" << m_input.getZipName() << "to" << target;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    bool independent = true;
    QSet<QString> names;
    QSet<QString> fileNames;
    QSet<QString> parentNames;
    qsizetype entryCount = 0;
    if (const auto scan = m_input.parseResult([&](ArchiveReader::File* file, bool& stop) -> Result<> {
            if (cancelled()) {
                stop = true;
                return {};
            }
            ++entryCount;
            if (independent && file->filename().startsWith(prefix)) {
                auto name = QDir::fromNativeSeparators(file->filename().mid(prefix.size()));
                if (name.startsWith('/')) name.remove(0, 1);
                if (name.endsWith('/')) name.chop(1);
                const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
                if (name.isEmpty() && file->isDirectory()) return file->skipResult();
                independent = file->isZip() && (file->isFile() || file->isDirectory())
                    && file->linkTarget().isEmpty() && QDir::cleanPath(name) == name
                    && !name.contains(':') && !names.contains(key);
                if (file->isFile()) {
                    if (parentNames.contains(key)) independent = false;
                    fileNames.insert(key);
                }
                for (int slash = key.indexOf('/'); slash >= 0; slash = key.indexOf('/', slash + 1)) {
                    const auto parent = key.left(slash);
                    if (fileNames.contains(parent)) independent = false;
                    parentNames.insert(parent);
                }
                names.insert(key);
            }
            if (file->isFile() && file->filename().startsWith(prefix)) {
                ++totalFiles;
                totalBytes += std::max<qint64>(0, file->size());
            }
            return file->skipResult();
        }); !scan) {
        return std::unexpected(tr("Failed to enumerate %1: %2").arg(m_input.getZipName(), scan.error()));
    }

    if (cancelled())
        return {};

    std::mutex state;
    std::atomic_bool failed{false};

    qint64 completedFiles = 0;
    qint64 completedBytes = 0;
    QStringList recentFiles;
    QString currentFile;
    QElapsedTimer updateTimer;
    const auto publish = [&](qint64 fileBytes, bool force = false) {
        if (!force && updateTimer.isValid() && updateTimer.elapsed() < 100)
            return;
        updateTimer.start();
        const auto current = totalBytes > 0 ? completedBytes + fileBytes : completedFiles;
        const auto total = totalBytes > 0 ? totalBytes : totalFiles;
        const QVariantMap activity{ { "kind", "extract" }, { "path", currentFile }, { "recentFiles", recentFiles },
                                    { "completedFiles", completedFiles }, { "totalFiles", totalFiles },
                                    { "unit", totalBytes > 0 ? "bytes" : "files" } };
        QMetaObject::invokeMethod(this, [this, activity, current, total] {
            if (isFinished()) return;
            setProperty("fileActivity", activity);
            setStatus(tr("Extracting modpack"));
            setDetails(activity.value("path").toString());
            setProgress(current, total);
        }, Qt::QueuedConnection);
    };
    publish(0, true);
    Result<> result;
    const auto archiveName = m_input.getZipName();
    // Workers stop on the first failure. Later cleanup and cancellation must not
    // replace the originating entry error with a generic callback failure.
    const auto fail = [&](const QString& reason) {
        std::lock_guard lock(state);
        if (!failed.exchange(true)) {
            finishIO();
            result = std::unexpected(tr("Failed to extract %1: %2").arg(archiveName, reason));
        }
    };
    // Stream solid archives and entries with order-dependent links in one pass.
    // Seekable ZIP readers can independently skip compressed entries.
    const auto workers = independent ? std::max<qint64>(1, std::min<qint64>(fileOperationPool().maxThreadCount(), totalFiles)) : 1;
    QList<qsizetype> ranges;
    for (qsizetype i = 0; i < workers; ++i) ranges.append(i);
    // Keep directory fixups alive until every child has been written.
    auto directoryWriter = ArchiveWriter::openDiskWriter();
    if (!directoryWriter)
        return std::unexpected(tr("Could not create disk writer for %1: %2").arg(target, directoryWriter.error()));
    std::mutex directoryMutex;
    processFiles(ranges, [&](qsizetype range) {
        if (failed.load() || cancelled())
            return;
        ArchiveReader reader = m_input;
        auto extPtr = ArchiveWriter::openDiskWriter();
        if (!extPtr) {
            fail(extPtr.error());
            return;
        }
        qsizetype index = 0;
        const auto begin = entryCount * range / workers;
        const auto end = entryCount * (range + 1) / workers;
        const auto parsed = reader.parseResult([&](ArchiveReader::File* f, bool& stop) -> Result<> {
            if (failed.load() || cancelled() || index >= end) {
                stop = true;
                return {};
            }
            if (index++ < begin)
                return f->skipResult();
            const auto fileName = f->filename();
            if (!fileName.startsWith(prefix)) return f->skipResult();
            auto original_name = QDir::fromNativeSeparators(fileName.mid(prefix.size()));
            if (original_name.isEmpty() && f->isDirectory()) return f->skipResult();
            const auto target_file_path = QDir::cleanPath(m_outputDir.absoluteFilePath(original_name));
            if (QDir::isAbsolutePath(original_name) || original_name.split('/').contains("..")
                || !target_top_dir.isParentOf(QUrl::fromLocalFile(target_file_path))) {
                return std::unexpected(tr("Archive entry %1 is outside %2.").arg(original_name, target));
            }
            const auto isFile = f->isFile();
            if (isFile) {
                const auto created = !QFileInfo::exists(target_file_path);
                std::lock_guard lock(state);
                if (created)
                    extracted.append(target_file_path);
                currentFile = original_name.startsWith('/') ? original_name.mid(1) : original_name;
                publish(0, completedFiles == 0);
            }
            qint64 written = 0;
            std::unique_lock directoryLock(directoryMutex, std::defer_lock);
            auto writer = extPtr->get();
            if (workers > 1 && f->isDirectory()) {
                directoryLock.lock();
                writer = directoryWriter->get();
            }
            if (const auto write = f->writeFileResult(writer, target_file_path, QDir(target), false, [&](qint64 bytes) {
                    if (!isFile) return;
                    std::lock_guard lock(state);
                    completedBytes += bytes - written;
                    written = bytes;
                    publish(0);
                }); !write) {
                return std::unexpected(tr("Failed to extract %1 to %2: %3").arg(original_name, target_file_path, write.error()));
            }
            std::lock_guard lock(state);
            if (isFile) {
                ++completedFiles;
                completedBytes += std::max<qint64>(0, f->size()) - written;
                currentFile = original_name;
                recentFiles.append(currentFile);
                if (recentFiles.size() > 96) recentFiles.removeFirst();
                publish(0);
            }

            return {};
        });
        if (!parsed)
            fail(parsed.error());
        if (const auto closed = ArchiveWriter::finishDiskWriter(*extPtr); !closed)
            fail(closed.error());
    });
    if (const auto closed = ArchiveWriter::finishDiskWriter(*directoryWriter); !closed)
        fail(closed.error());
    finishIO();
    if (!result || cancelled()) {
        for (const auto& path : std::as_const(extracted))
            QFile::remove(path);
        return result;
    }
    publish(0, true);
    return {};
}

void ExtractZipTask::finish()
{
    if (cancelled()) {
        emitAborted();
    } else if (const auto result = m_zipFuture.result(); !result) {
        emitFailed(result.error());
    } else {
        emitSucceeded();
    }
}

bool ExtractZipTask::abort()
{
    // The worker owns cleanup. Refuse a late abort once the output is committed.
    auto expected = Phase::Running;
    return m_phase.compare_exchange_strong(expected, Phase::Cancelled) || expected == Phase::Cancelled;
}
}  // namespace MMCZip
