// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (c) 2023-2024 Trial97 <alexandru.tripon97@gmail.com>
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
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "MMCZip.h"
#include <archive.h>
#include "FileSystem.h"
#include "archive/ArchiveReader.h"
#include "archive/ArchiveWriter.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <utility>

namespace MMCZip {
// ours
using FilterFunction = std::function<bool(const QString&)>;
#if defined(LAUNCHER_APPLICATION)
static Result<> mergeZipFiles(ArchiveWriter& into, const QFileInfo& from, QSet<QString>& contained, const FilterFunction& filter,
                              const FilterFunction& onFile)
{
    ArchiveReader reader(from.absoluteFilePath());
    return reader.parseResult([&](ArchiveReader::File* file, bool&) -> Result<> {
        const auto name = file->filename();
        if (onFile && !onFile(name))
            return std::unexpected(QObject::tr("JAR merge cancelled at %1.").arg(name));
        if ((filter && !filter(name)) || contained.contains(name))
            return file->skipResult();
        TRY(into.addFile(file));
        contained.insert(name);
        return {};
    });
}

Result<> createModdedJar(QString sourceJarPath, QString targetJarPath, const QList<Mod*>& mods, const FilterFunction& onFile)
{
    ArchiveWriter output(targetJarPath);
    TRY(output.open());
    const auto fail = [&](QString error) -> Result<> {
        if (const auto closed = output.close(); !closed)
            error += "\n" + closed.error();
        FS::deletePath(targetJarPath);
        return std::unexpected(error);
    };
    // Later components take priority. Keep Luna's per-entry cancellation and progress callback.
    QSet<QString> added;
    for (auto it = mods.crbegin(); it != mods.crend(); ++it) {
        const auto* mod = *it;
        if (!mod->enabled())
            continue;
        const auto info = mod->fileinfo();
        if (mod->type() == ResourceType::ZIPFILE) {
            if (auto result = mergeZipFiles(output, info, added, {}, onFile); !result)
                return fail(QObject::tr("Failed to merge %1: %2").arg(info.fileName(), result.error()));
            continue;
        }
        QFileInfoList files;
        if (mod->type() == ResourceType::SINGLEFILE) {
            files.append(info);
        } else if (mod->type() == ResourceType::FOLDER) {
            if (!collectFileListRecursively(info.absoluteFilePath(), {}, &files, {}))
                return fail(QObject::tr("Could not enumerate %1.").arg(info.absoluteFilePath()));
        } else {
            return fail(QObject::tr("Unknown JAR mod type for %1.").arg(info.fileName()));
        }
        const auto parent = info.absoluteDir();
        for (const auto& file : std::as_const(files)) {
            const auto name = parent.relativeFilePath(file.absoluteFilePath());
            if (onFile && !onFile(name))
                return fail(QObject::tr("JAR merge cancelled at %1.").arg(name));
            if (added.contains(name))
                continue;
            if (const auto result = output.addFile(file.absoluteFilePath(), name); !result)
                return fail(QObject::tr("Failed to add %1: %2").arg(name, result.error()));
            added.insert(name);
        }
    }
    const auto keep = [](const QString& key) { return !key.contains("META-INF"); };
    if (const auto result = mergeZipFiles(output, QFileInfo(sourceJarPath), added, keep, onFile); !result)
        return fail(QObject::tr("Failed to merge %1: %2").arg(sourceJarPath, result.error()));
    if (const auto result = output.close(); !result)
        return fail(result.error());
    return {};
}
#endif

Result<QStringList> extractSubDir(ArchiveReader* zip, const QString& subdir, const QString& target)
{
    if (!zip)
        return std::unexpected(QObject::tr("Missing archive reader."));
    const QDir root(target);
    const auto rootUrl = QUrl::fromLocalFile(root.absolutePath());
    auto prefix = QDir::fromNativeSeparators(subdir);
    while (prefix.startsWith('/'))
        prefix.remove(0, 1);
    if (!prefix.isEmpty() && !prefix.endsWith('/'))
        prefix += '/';

    TRY(zip->collectFiles());
    QStringList extracted;
    if (zip->getFiles().isEmpty())
        return extracted;
    auto writer = ArchiveWriter::openDiskWriter();
    if (!writer)
        return std::unexpected(QObject::tr("Could not create disk writer for %1: %2").arg(target, writer.error()));
    QStringList created;
    const auto parsed = zip->parseResult([&](ArchiveReader::File* file, bool&) -> Result<> {
        const auto name = FS::RemoveInvalidPathChars(file->filename());
        if (!name.startsWith(prefix))
            return file->skipResult();
        const auto relative = QDir::fromNativeSeparators(name.mid(prefix.size()));
        if (relative.isEmpty() && file->isDirectory())
            return file->skipResult();
        const auto path = QDir::cleanPath(root.absoluteFilePath(relative));
        if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.split('/').contains("..") ||
            !rootUrl.isParentOf(QUrl::fromLocalFile(path)))
            return std::unexpected(QObject::tr("Archive entry %1 is outside %2.").arg(name, target));
        if (file->isFile() && !QFileInfo::exists(path))
            created.append(path);
        if (const auto result = file->writeFileResult(writer->get(), path, root); !result)
            return std::unexpected(QObject::tr("Failed to extract %1 to %2: %3").arg(name, path, result.error()));
        extracted.append(file->isDirectory() && relative.endsWith('/') ? path + '/' : path);
        return {};
    });
    const auto closed = ArchiveWriter::finishDiskWriter(*writer);
    if (!parsed || !closed) {
        for (const auto& path : std::as_const(created))
            QFile::remove(path);
        return std::unexpected(QObject::tr("Failed to extract %1: %2").arg(zip->getZipName(), !parsed ? parsed.error() : closed.error()));
    }
    return extracted;
}

Result<QStringList> extractDir(QString fileCompressed, QString dir)
{
    return extractDir(fileCompressed, {}, dir);
}

Result<QStringList> extractDir(QString fileCompressed, QString subdir, QString dir)
{
    ArchiveReader zip(fileCompressed);
    return extractSubDir(&zip, subdir, dir);
}

Result<> extractFile(QString fileCompressed, QString file, QString target)
{
    ArchiveReader zip(fileCompressed);
    bool found = false;
    const auto destination = QFileInfo(target).absoluteFilePath();
    TRY(zip.parseResult([&](ArchiveReader::File* entry, bool& stop) -> Result<> {
        if (entry->filename() != file)
            return entry->skipResult();
        found = stop = true;
        auto writer = ArchiveWriter::openDiskWriter();
        if (!writer)
            return std::unexpected(QObject::tr("Could not create disk writer for %1: %2").arg(target, writer.error()));
        TRY(entry->writeFileResult(writer->get(), destination, QFileInfo(destination).absoluteDir()));
        return ArchiveWriter::finishDiskWriter(*writer);
    }));
    if (!found)
        return std::unexpected(QObject::tr("Entry %1 not found in %2.").arg(file, fileCompressed));
    return {};
}

bool collectFileListRecursively(const QString& rootDir, const QString& subDir, QFileInfoList* files, FilterFileFunction excludeFilter)
{
    QDir rootDirectory(rootDir);
    if (!rootDirectory.exists())
        return false;

    QDir directory;
    if (subDir == nullptr)
        directory = rootDirectory;
    else
        directory = QDir(subDir);

    if (!directory.exists())
        return false;  // shouldn't ever happen

    // recurse directories
    QFileInfoList entries = directory.entryInfoList(QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const auto& e : entries) {
        if (excludeFilter && excludeFilter(e)) continue;
        if (!collectFileListRecursively(rootDir, e.filePath(), files, excludeFilter))
            return false;
    }

    // collect files
    entries = directory.entryInfoList(QDir::Files | QDir::Hidden);
    for (const auto& e : entries) {
        if (excludeFilter && excludeFilter(e)) {
            QString relativeFilePath = rootDirectory.relativeFilePath(e.absoluteFilePath());
            qDebug() << "Skipping file" << relativeFilePath;
            continue;
        }

        files->append(e);  // we want the original paths for compressDirFiles
    }
    return true;
}
}  // namespace MMCZip
