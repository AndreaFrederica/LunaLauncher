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
    m_cancelled.store(true);
    m_zipFuture.waitForFinished();
}

void ExtractZipTask::executeTask()
{
    setAbortable(true);
    setStatus(tr("Scanning archive files"));
    setProperty("fileActivity", QVariantMap{ { "kind", "extract" } });
    m_zipFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this]() { return extractZip(); });
    connect(&m_zipWatcher, &QFutureWatcher<ZipResult>::finished, this, &ExtractZipTask::finish);
    m_zipWatcher.setFuture(m_zipFuture);
}

auto ExtractZipTask::extractZip() -> ZipResult
{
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
    if (const auto scan = m_input.parse([&](ArchiveReader::File* file) {
            if (m_cancelled.load()) return false;
            ++entryCount;
            if (independent && file->filename().startsWith(m_subdirectory)) {
                auto name = QDir::fromNativeSeparators(file->filename().mid(m_subdirectory.size()));
                if (name.startsWith('/')) name.remove(0, 1);
                if (name.endsWith('/')) name.chop(1);
                const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
                if (name.isEmpty() && file->isDirectory()) return file->skip();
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
            if (file->isFile() && file->filename().startsWith(m_subdirectory)) {
                ++totalFiles;
                totalBytes += std::max<qint64>(0, file->size());
            }
            return file->skip();
        }); !scan) {
        return ZipResult(tr("Failed to enumerate files in archive: %1").arg(scan.error()));
    }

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
    ZipResult result;
    auto fileName = m_input.getZipName();
    // Stream solid archives and entries with order-dependent links in one pass.
    // Seekable ZIP readers can independently skip compressed entries.
    const auto workers = independent ? std::max<qint64>(1, std::min<qint64>(fileOperationPool().maxThreadCount(), totalFiles)) : 1;
    QList<qsizetype> ranges;
    for (qsizetype i = 0; i < workers; ++i) ranges.append(i);
    // Keep directory fixups alive until every child has been written.
    auto directoryWriter = ArchiveWriter::createDiskWriter();
    std::mutex directoryMutex;
    processFiles(ranges, [&](qsizetype range) {
        ArchiveReader reader = m_input;
        auto extPtr = ArchiveWriter::createDiskWriter();
        auto ext = extPtr.get();
        qsizetype index = 0;
        const auto begin = entryCount * range / workers;
        const auto end = entryCount * (range + 1) / workers;
        const auto ok = reader.parse([&](ArchiveReader::File* f, bool& stop) {
            if (failed.load() || m_cancelled.load()) return false;
            if (index++ < begin) return f->skip();
            if (index > end) { stop = true; return true; }
            const auto fileName = f->filename();
            if (!fileName.startsWith(m_subdirectory)) return f->skip();
            auto original_name = QDir::fromNativeSeparators(fileName.mid(m_subdirectory.size()));
            if (!m_subdirectory.isEmpty() && original_name.startsWith('/')) original_name.remove(0, 1);
            if (original_name.isEmpty() && f->isDirectory()) return f->skip();
            const auto target_file_path = QDir::cleanPath(m_outputDir.absoluteFilePath(original_name));
            if (QDir::isAbsolutePath(original_name) || original_name.split('/').contains("..")
                || !target_top_dir.isParentOf(QUrl::fromLocalFile(target_file_path))) {
                std::lock_guard lock(state);
                if (!result) result = ZipResult(tr("Extracting %1 was cancelled, because it was effectively outside of the target path %2")
                                                   .arg(original_name, target));
                return false;
            }
            const auto isFile = f->isFile();
            if (isFile) {
                std::lock_guard lock(state);
                currentFile = original_name.startsWith('/') ? original_name.mid(1) : original_name;
                publish(0, completedFiles == 0);
            }
            qint64 written = 0;
            std::unique_lock directoryLock(directoryMutex, std::defer_lock);
            auto writer = ext;
            if (workers > 1 && f->isDirectory()) {
                directoryLock.lock();
                writer = directoryWriter.get();
            }
            if (!f->writeFile(writer, target_file_path, QDir(target), false, [&](qint64 bytes) {
                    if (!isFile) return;
                    std::lock_guard lock(state);
                    completedBytes += bytes - written;
                    written = bytes;
                    publish(0);
                })) {
                std::lock_guard lock(state);
                if (!result) result = ZipResult(tr("Failed to extract file %1 to %2").arg(original_name, target_file_path));
                return false;
            }
            std::lock_guard lock(state);
            if (isFile) extracted.append(target_file_path);
            if (isFile) {
                ++completedFiles;
                completedBytes += std::max<qint64>(0, f->size()) - written;
                currentFile = original_name;
                recentFiles.append(currentFile);
                if (recentFiles.size() > 96) recentFiles.removeFirst();
                publish(0);
            }

            return true;
        });
        if (!ok) {
            std::lock_guard lock(state);
            if (!result && !m_cancelled.load())
                result = ZipResult(tr("Failed to parse file %1: %2").arg(fileName, ok.error()));
            failed.store(true);
        }
    });
    directoryWriter.reset();
    if (failed.load()) {
        for (const auto& path : extracted) QFile::remove(path);
        return result.has_value() ? result : ZipResult(tr("Failed to parse file %1").arg(fileName));
    }
    publish(0, true);
    return ZipResult();
}

void ExtractZipTask::finish()
{
    if (m_cancelled.load()) {
        emitAborted();
    } else if (auto result = m_zipFuture.result(); result.has_value()) {
        emitFailed(result.value());
    } else {
        emitSucceeded();
    }
}

bool ExtractZipTask::abort()
{
    if (m_zipFuture.isRunning()) {
        m_cancelled.store(true);
        // NOTE: Here we don't do `emitAborted()` because it will be done when `m_build_zip_future` actually cancels, which may not occur
        // immediately.
        return true;
    }
    return false;
}

}  // namespace MMCZip
