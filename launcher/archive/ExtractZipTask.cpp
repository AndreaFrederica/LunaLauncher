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
    if (!m_input.parse([&](ArchiveReader::File* file) {
            if (m_cancelled.load()) return false;
            if (file->isFile() && file->filename().startsWith(m_subdirectory)) {
                ++totalFiles;
                totalBytes += std::max<qint64>(0, file->size());
            }
            return file->skip();
        })) {
        return ZipResult(tr("Failed to enumerate files in archive"));
    }

    auto extPtr = ArchiveWriter::createDiskWriter();
    auto ext = extPtr.get();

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
    if (!m_input.parse([&](ArchiveReader::File* f) {
            if (m_cancelled.load())
                return false;
            QString file_name = f->filename();
            if (!file_name.startsWith(m_subdirectory)) {
                f->skip();
                return true;
            }

            auto relative_file_name = QDir::fromNativeSeparators(file_name.mid(m_subdirectory.size()));
            auto original_name = relative_file_name;


            // Fix subdirs/files ending with a / getting transformed into absolute paths
            if (relative_file_name.startsWith('/'))
                relative_file_name = relative_file_name.mid(1);

            // Fix weird "folders with a single file get squashed" thing
            QString sub_path;
            if (relative_file_name.contains('/') && !relative_file_name.endsWith('/')) {
                sub_path = relative_file_name.section('/', 0, -2) + '/';
                FS::ensureFolderPathExists(FS::PathCombine(target, sub_path));

                relative_file_name = relative_file_name.split('/').last();
            }

            QString target_file_path;
            if (relative_file_name.isEmpty()) {
                target_file_path = target + '/';
            } else {
                target_file_path = FS::PathCombine(target_top_dir.toLocalFile(), sub_path, relative_file_name);
                if (relative_file_name.endsWith('/') && !target_file_path.endsWith('/'))
                    target_file_path += '/';
            }

            if (!target_top_dir.isParentOf(QUrl::fromLocalFile(target_file_path))) {
                result = ZipResult(tr("Extracting %1 was cancelled, because it was effectively outside of the target path %2")
                                       .arg(relative_file_name, target));
                return false;
            }

            const auto isFile = f->isFile();
            if (isFile) {
                currentFile = original_name.startsWith('/') ? original_name.mid(1) : original_name;
                publish(0, completedFiles == 0);
            }
            if (!f->writeFile(ext, target_file_path, QDir(target), false, [&](qint64 bytes) {
                    if (isFile) publish(bytes);
                })) {
                result = ZipResult(tr("Failed to extract file %1 to %2").arg(original_name, target_file_path));
                return false;
            }
            extracted.append(target_file_path);
            if (isFile) {
                ++completedFiles;
                completedBytes += std::max<qint64>(0, f->size());
                recentFiles.append(currentFile);
                if (recentFiles.size() > 96) recentFiles.removeFirst();
                publish(0);
            }

            qDebug() << "Extracted file" << relative_file_name << "to" << target_file_path;
            return true;
        })) {
        FS::removeFiles(extracted);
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
