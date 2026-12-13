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

#include "Handle.h"
#include "Result.h"
#include <archive.h>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QIODevice>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

struct archive_entry;
namespace MMCZip {
class ArchiveReader {
   public:
    using ArchivePtr = Handle<struct archive, archive_read_free>;
    explicit ArchiveReader(QString fileName, QString passphrase = {})
        : m_archivePath(std::move(fileName)), m_passphrase(std::move(passphrase))
    {}
    virtual ~ArchiveReader() = default;

    QStringList getFiles();
    QString getZipName();
    Result<> collectFiles(bool onlyFiles = true);
    bool exists(const QString& filePath) const;

    class File {
       public:
        File();
        virtual ~File() = default;

        QString filename();
        bool isFile();
        bool isDirectory();
        QString linkTarget();
        bool isHardLink();
        bool isEncrypted();
        bool isZip() const;
        qint64 size();
        QDateTime dateTime();
        const char* error();

        QByteArray readAll(int* outStatus = nullptr);
        bool copyTo(QIODevice& output, qint64 maximumBytes = -1);
        bool skip();
        Result<> skipResult();
        Result<> writeFileResult(archive* out, const QString& targetFileName, std::optional<QDir> root = {}, bool notBlock = false,
                                 const std::function<void(qint64)>& progress = {});
        bool writeFile(archive* out, const QString& targetFileName = "", bool notBlock = false);
        bool writeFile(archive* out, const QString& targetFileName, std::optional<QDir> root, bool notBlock = false,
                       const std::function<void(qint64)>& progress = {});

       private:
        int readNextHeader();

       private:
        friend ArchiveReader;
        ArchivePtr m_archive;
        archive_entry* m_entry;
    };

    std::unique_ptr<File> goToFile(const QString& filename);
    // Keep the bool callback interface for existing loaders. Result callbacks
    // propagate the original failure instead of reducing it to an entry name.
    Result<> parseResult(const std::function<Result<>(File*, bool&)>&);
    Result<> parse(const std::function<bool(File*)>&);
    Result<> parse(const std::function<bool(File*, bool&)>&);

   private:
    QString m_archivePath;
    QString m_passphrase;
    size_t m_blockSize = 10240;

    QStringList m_fileNames;
};
}  // namespace MMCZip
