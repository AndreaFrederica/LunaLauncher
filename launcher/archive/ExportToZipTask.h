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
#pragma once

#include <QDir>
#include <QFileInfoList>
#include <QFuture>
#include <QFutureWatcher>
#include <atomic>

#include "Result.h"
#include "archive/ArchiveWriter.h"
#include "tasks/Task.h"

namespace MMCZip {
class ExportToZipTask : public Task {
    Q_OBJECT
   public:
    ExportToZipTask(QString outputPath, QDir dir, QFileInfoList files, QString destinationPrefix = "", bool followSymlinks = false)
        : m_outputPath(outputPath)
        , m_output(outputPath)
        , m_dir(dir)
        , m_files(files)
        , m_destinationPrefix(destinationPrefix)
        , m_followSymlinks(followSymlinks)
    {
        setAbortable(true);
    };
    ExportToZipTask(QString outputPath, QString dir, QFileInfoList files, QString destinationPrefix = "", bool followSymlinks = false)
        : ExportToZipTask(outputPath, QDir(dir), files, destinationPrefix, followSymlinks) {};

    ~ExportToZipTask() override;

    void omitInstanceIdentity() { m_omitInstanceIdentity = true; }
    void setExcludeFiles(QStringList excludeFiles) { m_excludeFiles = excludeFiles; }
    void addExtraFile(QString fileName, QByteArray data) { m_extraFiles.insert(fileName, data); }

   protected:
    virtual void executeTask() override;
    bool abort() override;

    Result<> exportZip();
    void finish();

   private:
    QString m_outputPath;
    ArchiveWriter m_output;
    QDir m_dir;
    QFileInfoList m_files;
    QString m_destinationPrefix;
    bool m_followSymlinks;
    bool m_omitInstanceIdentity = false;
    QStringList m_excludeFiles;
    QHash<QString, QByteArray> m_extraFiles;

    enum class Phase { Running, Cancelled, Finished };
    std::atomic<Phase> m_phase{ Phase::Finished };
    bool cancelled() const { return m_phase.load() == Phase::Cancelled; }
    void finishIO()
    {
        auto expected = Phase::Running;
        m_phase.compare_exchange_strong(expected, Phase::Finished);
    }
    QFuture<Result<>> m_buildZipFuture;
    QFutureWatcher<Result<>> m_buildZipWatcher;
};
}  // namespace MMCZip
