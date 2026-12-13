// SPDX-License-Identifier: GPL-3.0-only AND LicenseRef-PublicDomain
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
 *
 *  Additional note: Portions of this file are released into the public domain
 *  under LicenseRef-PublicDomain.
 */
#include "ArchiveReader.h"
#include <archive.h>
#include <archive_entry.h>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

namespace MMCZip {
static void configureReader(archive* archive, const QString& passphrase)
{
    archive_read_support_format_all(archive);
    archive_read_support_filter_all(archive);
    if (!passphrase.isEmpty()) {
        const auto utf8 = passphrase.toUtf8();
        archive_read_add_passphrase(archive, utf8.constData());
    }
}

QStringList ArchiveReader::getFiles()
{
    return m_fileNames;
}

Result<> ArchiveReader::collectFiles(bool onlyFiles)
{
    m_fileNames.clear();
    QStringList entries;
    const auto result = parseResult([&entries, onlyFiles](File* f, bool&) {
        if (!onlyFiles || f->isFile()) {
            entries << f->filename();
        }
        return f->skipResult();
    });
    if (result)
        m_fileNames = std::move(entries);
    return result;
}

using getPathFunc = std::function<const char*(archive_entry*)>;
static QString decodeLibArchivePath(archive_entry* entry, const getPathFunc& getUtf8Path, const getPathFunc& getPath)
{
    auto fileName = QString::fromUtf8(getUtf8Path(entry));
    if (fileName.isEmpty()) {
        fileName = QString::fromLocal8Bit(getPath(entry));
    }
    return fileName;
}

QString ArchiveReader::File::filename()
{
    return decodeLibArchivePath(m_entry, archive_entry_pathname_utf8, archive_entry_pathname);
}

bool ArchiveReader::File::isDirectory()
{
    return archive_entry_filetype(m_entry) == AE_IFDIR;
}

QString ArchiveReader::File::linkTarget()
{
    if (archive_entry_hardlink(m_entry))
        return decodeLibArchivePath(m_entry, archive_entry_hardlink_utf8, archive_entry_hardlink);
    return decodeLibArchivePath(m_entry, archive_entry_symlink_utf8, archive_entry_symlink);
}

bool ArchiveReader::File::isHardLink()
{
    return archive_entry_hardlink(m_entry) != nullptr;
}

QByteArray ArchiveReader::File::readAll(int* outStatus)
{
    QByteArray data;
    const void* buff = nullptr;
    size_t size = 0;
    la_int64_t offset = 0;

    int status = 0;
    while ((status = archive_read_data_block(m_archive.get(), &buff, &size, &offset)) == ARCHIVE_OK) {
        data.append(static_cast<const char*>(buff), static_cast<qsizetype>(size));
    }
    if (status != ARCHIVE_EOF && status != ARCHIVE_OK) {
        qWarning() << "libarchive read error:" << archive_error_string(m_archive.get());
    }
    if (outStatus) {
        *outStatus = status;
    }
    return data;
}

bool ArchiveReader::File::copyTo(QIODevice& output, qint64 maximumBytes)
{
    const void* buffer = nullptr;
    size_t size = 0;
    la_int64_t offset = 0;

    int status = ARCHIVE_OK;
    qint64 written = 0;
    while ((status = archive_read_data_block(m_archive.get(), &buffer, &size, &offset)) == ARCHIVE_OK) {
        if (maximumBytes >= 0 && (size > static_cast<quint64>(maximumBytes - written))) return false;
        if (output.write(static_cast<const char*>(buffer), static_cast<qint64>(size)) != static_cast<qint64>(size)) {
            qWarning() << "Failed writing extracted archive member:" << output.errorString();
            return false;
        }
        written += static_cast<qint64>(size);
    }
    if (status != ARCHIVE_EOF) {
        qWarning() << "libarchive read error:" << archive_error_string(m_archive.get());
        return false;
    }
    return true;
}

QDateTime ArchiveReader::File::dateTime()
{
    auto mtime = archive_entry_mtime(m_entry);
    auto mtime_nsec = archive_entry_mtime_nsec(m_entry);
    auto dt = QDateTime::fromSecsSinceEpoch(mtime);
    return dt.addMSecs(mtime_nsec / 1e6);
}

int ArchiveReader::File::readNextHeader()
{
    return archive_read_next_header(m_archive.get(), &m_entry);
}

auto ArchiveReader::goToFile(const QString& filename) -> std::unique_ptr<File>
{
    auto f = std::make_unique<File>();
    auto* a = f->m_archive.get();
    if (!a)
        return nullptr;
    configureReader(a, m_passphrase);
    std::wstring fileName(m_archivePath.size(), L'\0');
    fileName.resize(m_archivePath.toWCharArray(fileName.data()));
    if (archive_read_open_filename_w(a, fileName.data(), m_blockSize) != ARCHIVE_OK) {
        qCritical() << "Failed to open archive file:" << m_archivePath << "-" << archive_error_string(a);
        return nullptr;
    }

    while (f->readNextHeader() == ARCHIVE_OK) {
        if (f->filename() == filename) {
            return f;
        }
        f->skip();
    }

    archive_read_close(a);
    return nullptr;
}

static Result<> copyData(archive* reader, archive* writer, bool stream, const std::function<void(qint64)>& progress)
{
    const void* buffer = nullptr;
    size_t size = 0;
    la_int64_t offset = 0;
    for (;;) {
        const auto status = archive_read_data_block(reader, &buffer, &size, &offset);
        if (status == ARCHIVE_EOF)
            return {};
        if (status != ARCHIVE_OK)
            return std::unexpected(QObject::tr("Failed to read archive data: %1").arg(QString::fromLocal8Bit(archive_error_string(reader))));
        if (stream) {
            const auto written = archive_write_data(writer, buffer, size);
            if (written < 0 || static_cast<size_t>(written) != size)
                return std::unexpected(QObject::tr("Incomplete archive write: %1").arg(QString::fromLocal8Bit(archive_error_string(writer))));
        } else if (archive_write_data_block(writer, buffer, size, offset) < ARCHIVE_OK) {
            return std::unexpected(QObject::tr("Failed to write archive data: %1").arg(QString::fromLocal8Bit(archive_error_string(writer))));
        }
        if (progress)
            progress(offset + static_cast<qint64>(size));
    }
}

static bool willEscapeRoot(const QDir& root, archive_entry* entry)
{
    auto entryPath = decodeLibArchivePath(entry, archive_entry_pathname_utf8, archive_entry_pathname);
    auto linkTarget = decodeLibArchivePath(entry, archive_entry_symlink_utf8, archive_entry_symlink);
    auto hardLink = decodeLibArchivePath(entry, archive_entry_hardlink_utf8, archive_entry_hardlink);

    if (entryPath.isEmpty() || (linkTarget.isEmpty() && hardLink.isEmpty())) {
        return false;
    }

    bool isHardLink = false;
    if (isHardLink = linkTarget.isEmpty(); isHardLink) {
        linkTarget = hardLink;
    }

    QString linkFullPath = root.filePath(entryPath);
    auto rootDir = QUrl::fromLocalFile(root.absolutePath());

    if (!rootDir.isParentOf(QUrl::fromLocalFile(linkFullPath))) {
        return true;
    }

    QDir linkDir = QFileInfo(linkFullPath).dir();
    if (!QDir::isAbsolutePath(linkTarget)) {
        linkTarget = (!isHardLink ? linkDir : root).filePath(linkTarget);
    }
    return !rootDir.isParentOf(QUrl::fromLocalFile(QDir::cleanPath(linkTarget)));
}

bool ArchiveReader::File::writeFile(archive* out, const QString& targetFileName, bool notBlock)
{
    return writeFile(out, targetFileName, {}, notBlock);
}

bool ArchiveReader::File::writeFile(archive* out, const QString& targetFileName, std::optional<QDir> root, bool notBlock,
                                    const std::function<void(qint64)>& progress)
{
    const auto result = writeFileResult(out, targetFileName, root, notBlock, progress);
    if (!result)
        qWarning() << result.error();
    return result.has_value();
}

Result<> ArchiveReader::File::writeFileResult(archive* out, const QString& targetFileName, std::optional<QDir> root, bool notBlock,
                                              const std::function<void(qint64)>& progress)
{
    if (!out)
        return std::unexpected(QObject::tr("No archive writer for %1.").arg(filename()));
    auto* entry = m_entry;
    Handle<archive_entry, archive_entry_free> entryClone;
    if (!targetFileName.isEmpty()) {
        entryClone.reset(archive_entry_clone(m_entry));
        if (!entryClone)
            return std::unexpected(QObject::tr("Could not clone archive entry %1.").arg(filename()));
        entry = entryClone.get();
        archive_entry_set_pathname_utf8(entry, targetFileName.toUtf8().constData());
    }
    if (root && willEscapeRoot(*root, entry))
        return std::unexpected(QObject::tr("Archive link %1 points outside %2.").arg(filename(), root->absolutePath()));
    if (archive_write_header(out, entry) != ARCHIVE_OK)
        return std::unexpected(QObject::tr("Failed to write header for %1: %2").arg(filename(), QString::fromLocal8Bit(archive_error_string(out))));
    if (archive_entry_size(m_entry) > 0) {
        if (auto result = copyData(m_archive.get(), out, notBlock, progress); !result)
            return std::unexpected(QStringLiteral("%1: %2").arg(filename(), result.error()));
    }
    const auto status = archive_write_finish_entry(out);
    if (status < ARCHIVE_OK) {
        const auto message = QObject::tr("Failed to finish entry %1: %2").arg(filename(), QString::fromLocal8Bit(archive_error_string(out)));
        if (status < ARCHIVE_WARN)
            return std::unexpected(message);
        qWarning() << message;
    }
    return {};
}

Result<> ArchiveReader::parse(const std::function<bool(File*, bool&)>& doStuff)
{
    return parseResult([&](File* file, bool& stop) -> Result<> {
        if (doStuff(file, stop))
            return {};
        const auto detail = QString::fromLocal8Bit(file->error());
        return std::unexpected(detail.isEmpty() ? QObject::tr("Could not process archive entry %1.").arg(file->filename()) : detail);
    });
}

Result<> ArchiveReader::parseResult(const std::function<Result<>(File*, bool&)>& doStuff)
{
    auto f = std::make_unique<File>();
    auto* a = f->m_archive.get();
    if (!a)
        return std::unexpected(QObject::tr("Could not allocate archive reader."));
    configureReader(a, m_passphrase);
    std::wstring fileName(m_archivePath.size(), L'\0');
    fileName.resize(m_archivePath.toWCharArray(fileName.data()));
    const auto error = [&] (const QString& fallback) -> Result<> {
        const auto detail = QString::fromLocal8Bit(f->error());
        return std::unexpected(QStringLiteral("%1: %2").arg(m_archivePath, detail.isEmpty() ? fallback : fallback + " " + detail));
    };
    if (archive_read_open_filename_w(a, fileName.data(), m_blockSize) != ARCHIVE_OK)
        return error(QObject::tr("Could not open archive."));

    bool stop = false;
    while (!stop) {
        const int status = f->readNextHeader();
        if (status == ARCHIVE_EOF)
            break;
        if (status != ARCHIVE_OK)
            return error(QObject::tr("Could not read archive header."));
        TRY(doStuff(f.get(), stop));
    }
    if (archive_read_close(a) != ARCHIVE_OK)
        return error(QObject::tr("Could not close archive."));
    return {};
}

Result<> ArchiveReader::parse(const std::function<bool(File*)>& doStuff)
{
    return parse([doStuff](File* f, bool&) { return doStuff(f); });
}

bool ArchiveReader::File::isFile()
{
    return (archive_entry_filetype(m_entry) & AE_IFMT) == AE_IFREG;
}
bool ArchiveReader::File::isZip() const
{
    return (archive_format(m_archive.get()) & ARCHIVE_FORMAT_BASE_MASK) == ARCHIVE_FORMAT_ZIP
        && archive_filter_code(m_archive.get(), 0) == ARCHIVE_FILTER_NONE;
}
bool ArchiveReader::File::isEncrypted()
{
    return archive_entry_is_encrypted(m_entry) == 1;
}
qint64 ArchiveReader::File::size()
{
    return archive_entry_size(m_entry);
}
bool ArchiveReader::File::skip()
{
    return skipResult().has_value();
}
Result<> ArchiveReader::File::skipResult()
{
    if (archive_read_data_skip(m_archive.get()) != ARCHIVE_OK)
        return std::unexpected(QObject::tr("Failed to skip %1: %2").arg(filename(), QString::fromLocal8Bit(error())));
    return {};
}
const char* ArchiveReader::File::error()
{
    return archive_error_string(m_archive.get());
}
QString ArchiveReader::getZipName()
{
    return m_archivePath;
}

bool ArchiveReader::exists(const QString& filePath) const
{
    if (filePath == QLatin1String("/") || filePath.isEmpty()) {
        return true;
    }
    // Normalize input path (remove trailing slash, if any)
    QString normalizedPath = QDir::cleanPath(filePath);
    if (normalizedPath.startsWith('/')) {
        normalizedPath.remove(0, 1);
    }
    if (normalizedPath == QLatin1String(".")) {
        return true;
    }
    if (normalizedPath == QLatin1String("..")) {
        return false;  // root only
    }

    // Check for exact file match
    if (m_fileNames.contains(normalizedPath, Qt::CaseInsensitive)) {
        return true;
    }

    // Check for directory existence by seeing if any file starts with that path
    QString dirPath = normalizedPath + QLatin1Char('/');
    for (const QString& f : m_fileNames) {
        if (f.startsWith(dirPath, Qt::CaseInsensitive)) {
            return true;
        }
    }

    return false;
}

ArchiveReader::File::File() : m_archive(archive_read_new()) {}
}  // namespace MMCZip
