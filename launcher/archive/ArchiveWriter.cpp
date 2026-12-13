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
#include "ArchiveWriter.h"
#include <archive.h>
#include <archive_entry.h>
#include <sys/stat.h>

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QDebug>

#include <memory>

#if defined Q_OS_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
#include <windows.h>
#include <fileapi.h>
// clang-format on
#endif

namespace MMCZip {

ArchiveWriter::ArchiveWriter(const QString& archiveName) : m_filename(archiveName) {}

namespace {
QString writerError(archive* writer, const QString& context)
{
    const auto detail = QString::fromLocal8Bit(archive_error_string(writer));
    return detail.isEmpty() ? context : context + ": " + detail;
}

// Take ownership once. libarchive invalidates all diagnostics on free, even on failure.
Result<> closeWriter(archive* writer, const QString& name)
{
    if (!writer)
        return {};
    QStringList errors;
    if (archive_write_close(writer) != ARCHIVE_OK)
        errors.append(writerError(writer, QObject::tr("Failed to close %1").arg(name)));
    if (archive_write_free(writer) != ARCHIVE_OK)
        errors.append(QObject::tr("Failed to free archive writer for %1.").arg(name));
    if (!errors.isEmpty())
        return std::unexpected(errors.join("; "));
    return {};
}
}  // namespace

ArchiveWriter::~ArchiveWriter()
{
    TRY_OR_LOG(close());
}

Result<> ArchiveWriter::open()
{
    if (m_filename.isEmpty())
        return std::unexpected(QObject::tr("Archive filename not set."));
    TRY(close());
    Handle<archive, archive_write_free> writer(archive_write_new());
    if (!writer)
        return std::unexpected(QObject::tr("Could not allocate archive writer for %1.").arg(m_filename));
    if (archive_write_set_format_by_name(writer, m_format.toUtf8().constData()) != ARCHIVE_OK)
        return std::unexpected(writerError(writer, QObject::tr("Failed to set archive format for %1").arg(m_filename)));
    if (archive_write_set_options(writer, "hdrcharset=UTF-8") != ARCHIVE_OK)
        return std::unexpected(writerError(writer, QObject::tr("Failed to set archive charset for %1").arg(m_filename)));
    const auto path = m_filename.toStdWString();
    if (archive_write_open_filename_w(writer, path.c_str()) != ARCHIVE_OK)
        return std::unexpected(writerError(writer, QObject::tr("Failed to open %1 for writing").arg(m_filename)));
    m_archive = std::move(writer);
    return {};
}

Result<> ArchiveWriter::close()
{
    return closeWriter(m_archive.release(), m_filename);
}

Result<> ArchiveWriter::addFile(const QString& fileName, const QString& fileDest)
{
    if (!m_archive)
        return std::unexpected(QObject::tr("Archive %1 is not open.").arg(m_filename));
    QFileInfo fileInfo(fileName);
    if (!fileInfo.exists()) {
        return std::unexpected(QObject::tr("File does not exist: %1").arg(fileName));
    }

    Handle<archive_entry, archive_entry_free> entry(archive_entry_new());
    if (!entry) {
        return std::unexpected(QObject::tr("Could not allocate archive entry for %1.").arg(fileDest));
    }

    auto fileDestUtf8 = fileDest.toUtf8();
    archive_entry_set_pathname_utf8(entry, fileDestUtf8.constData());

#if defined Q_OS_WIN32
    {
        // Windows needs to use this method, thanks I hate it.

        auto widePath = fileInfo.absoluteFilePath().toStdWString();
        HANDLE file_handle = CreateFileW(widePath.data(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file_handle == INVALID_HANDLE_VALUE) {
            return std::unexpected(QObject::tr("Could not stat %1.").arg(fileName));
        }

        Handle<void, CloseHandle> file(file_handle);
        BY_HANDLE_FILE_INFORMATION file_info;
        if (!GetFileInformationByHandle(file, &file_info)) {
            return std::unexpected(QObject::tr("Could not stat %1.").arg(fileName));
        }

        archive_entry_copy_bhfi(entry, &file_info);
    }
#else
    {
        // this only works for multibyte encoded filenames if the local is properly set,
        // a wide character version doesn't seem to exist: here's hoping...

        QByteArray utf8 = fileInfo.absoluteFilePath().toUtf8();
        const char* cpath = utf8.constData();
        struct stat st;
        if (stat(cpath, &st) != 0) {
            return std::unexpected(QObject::tr("Could not stat %1.").arg(fileName));
        }

        // This should handle the copying of most attributes
        archive_entry_copy_stat(entry, &st);
    }
#endif

    // However:
    // "The [filetype] constants used by stat(2) may have different numeric values from the corresponding [libarchive constants]."
    // - `archive_entry_stat(3)`
    if (fileInfo.isSymLink()) {
        archive_entry_set_filetype(entry, AE_IFLNK);

        // We also need to manually copy some attributes from the link itself, as `stat` above operates on its target
        auto target = fileInfo.symLinkTarget().toUtf8();
        archive_entry_set_symlink_utf8(entry, target.constData());
        archive_entry_set_size(entry, 0);
        archive_entry_set_perm(entry, fileInfo.permissions());
    } else if (fileInfo.isFile()) {
        archive_entry_set_filetype(entry, AE_IFREG);
    } else {
        return std::unexpected(QObject::tr("Unsupported file type: %1").arg(fileName));
    }

    if (archive_write_header(m_archive, entry) != ARCHIVE_OK) {
        return std::unexpected(writerError(m_archive, QObject::tr("Failed to write header for %1").arg(fileDest)));
    }

    if (fileInfo.isFile() && !fileInfo.isSymLink()) {
        QFile file(fileInfo.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            return std::unexpected(QObject::tr("Failed to open %1: %2").arg(fileName, file.errorString()));
        }

        constexpr qint64 chunkSize = 8192;
        QByteArray buffer;
        buffer.resize(chunkSize);

        while (!file.atEnd()) {
            auto bytesRead = file.read(buffer.data(), chunkSize);
            if (bytesRead <= 0) {
                return std::unexpected(QObject::tr("Failed to read %1: %2").arg(fileName, file.errorString()));
            }

            if (archive_write_data(m_archive, buffer.constData(), bytesRead) != bytesRead) {
                return std::unexpected(writerError(m_archive, QObject::tr("Incomplete write for %1").arg(fileDest)));
            }
        }
    }

    if (archive_write_finish_entry(m_archive) != ARCHIVE_OK)
        return std::unexpected(writerError(m_archive, QObject::tr("Failed to finish %1").arg(fileDest)));
    return {};
}

Result<> ArchiveWriter::addFile(const QString& fileDest, const QByteArray& data)
{
    if (!m_archive)
        return std::unexpected(QObject::tr("Archive %1 is not open.").arg(m_filename));
    Handle<archive_entry, archive_entry_free> entry(archive_entry_new());
    if (!entry) {
        return std::unexpected(QObject::tr("Could not allocate archive entry for %1.").arg(fileDest));
    }

    auto fileDestUtf8 = fileDest.toUtf8();
    archive_entry_set_pathname_utf8(entry, fileDestUtf8.constData());
    archive_entry_set_perm(entry, 0644);

    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_size(entry, data.size());

    if (archive_write_header(m_archive, entry) != ARCHIVE_OK) {
        return std::unexpected(writerError(m_archive, QObject::tr("Failed to write header for %1").arg(fileDest)));
    }

    if (archive_write_data(m_archive, data.constData(), data.size()) != data.size()) {
        return std::unexpected(writerError(m_archive, QObject::tr("Incomplete write for %1").arg(fileDest)));
    }
    if (archive_write_finish_entry(m_archive) != ARCHIVE_OK)
        return std::unexpected(writerError(m_archive, QObject::tr("Failed to finish %1").arg(fileDest)));
    return {};
}

Result<> ArchiveWriter::addFile(ArchiveReader::File* f)
{
    if (!f || !m_archive)
        return std::unexpected(QObject::tr("Missing entry or unopened archive %1.").arg(m_filename));
    return f->writeFileResult(m_archive, {}, {}, true);
}

Result<ArchiveWriter::DiskWriter> ArchiveWriter::openDiskWriter()
{
    const int flags = ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_ACL | ARCHIVE_EXTRACT_FFLAGS |
                      ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_SYMLINKS;
    DiskWriter writer(archive_write_disk_new(), [](archive* disk) { TRY_OR_LOG(closeWriter(disk, QObject::tr("disk writer"))); });
    if (!writer)
        return std::unexpected(QObject::tr("Could not allocate disk writer."));
    if (archive_write_disk_set_options(writer.get(), flags) != ARCHIVE_OK || archive_write_disk_set_standard_lookup(writer.get()) != ARCHIVE_OK)
        return std::unexpected(writerError(writer.get(), QObject::tr("Could not configure disk writer")));
    return writer;
}

Result<> ArchiveWriter::finishDiskWriter(DiskWriter& writer)
{
    return closeWriter(writer.release(), QObject::tr("disk writer"));
}
}  // namespace MMCZip
