// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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

#include "HttpMetaCache.h"
#include "FileSystem.h"
#include "Json.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

#include <QDebug>

#include "net/Logging.h"

auto MetaEntry::getFullPath() -> QString
{
    if (m_transient && m_basePath.isEmpty()) return {};
    // FIXME: make local?
    return FS::PathCombine(m_basePath, m_relativePath);
}

HttpMetaCache::HttpMetaCache(QString path) : QObject(), m_index_file(path)
{
    saveBatchingTimer.setSingleShot(true);
    saveBatchingTimer.setTimerType(Qt::VeryCoarseTimer);

    connect(&saveBatchingTimer, &QTimer::timeout, this, &HttpMetaCache::SaveNow);
}

HttpMetaCache::~HttpMetaCache()
{
    saveBatchingTimer.stop();
    SaveNow();
}

int HttpMetaCache::entryCount(const QString& kind) const
{
    int count = 0;
    for (const auto& group : m_entries)
        for (const auto& entry : group.entry_list)
            if (entry && !entry->m_stale && (kind == "all" || entryKind(entry->m_baseId, entry->m_relativePath) == kind)) ++count;
    return count;
}

qint64 HttpMetaCache::byteCount(const QString& kind) const
{
    qint64 total = 0;
    for (const auto& group : m_entries) {
        for (const auto& entry : group.entry_list) {
            if (!entry || entry->m_stale || (kind != "all" && entryKind(entry->m_baseId, entry->m_relativePath) != kind)) continue;
            total += QFileInfo(FS::PathCombine(group.base_path, entry->m_relativePath)).size();
        }
    }
    return total;
}

auto HttpMetaCache::getEntry(QString base, QString resource_path) -> MetaEntryPtr
{
    // no base. no base path. can't store
    if (!m_entries.contains(base)) {
        // TODO: log problem
        return {};
    }

    EntryMap& map = m_entries[base];
    if (map.entry_list.contains(resource_path)) {
        return map.entry_list[resource_path];
    }

    return {};
}

QString HttpMetaCache::entryKind(const QString& base, const QString& path)
{
    // These are installed runtime files, not redundant download copies.
    if (base == "libraries" || base == "fmllibs" || base == "asset_indexes" || base == "translations") return "runtime";
    const auto name = path.toLower();
    const QStringList archives{ ".jar", ".zip", ".mrpack", ".7z", ".tar.gz", ".tgz", ".tar.xz", ".tar.bz2", ".exe", ".msi" };
    for (const auto& suffix : archives)
        if (name.endsWith(suffix)) return "artifacts";
    return "metadata";
}

bool HttpMetaCache::evictKind(const QString& kind)
{
    bool success = true;
    const auto selected = entries(kind);
    for (const auto& value : selected) {
        const auto entry = value.toObject();
        success = removeEntry(entry["base"].toString(), entry["path"].toString()) && success;
    }
    SaveNow();
    return success;
}

QJsonArray HttpMetaCache::entries(const QString& kind) const
{
    QJsonArray result;
    for (auto group = m_entries.cbegin(); group != m_entries.cend(); ++group) {
        for (const auto& entry : group->entry_list) {
            if (!entry || entry->m_stale || (kind != "all" && entryKind(group.key(), entry->m_relativePath) != kind)) continue;
            const QFileInfo file(FS::PathCombine(group->base_path, entry->m_relativePath));
            result.append(QJsonObject{ { "base", group.key() }, { "path", entry->m_relativePath },
                { "filePath", file.absoluteFilePath() }, { "bytes", file.size() },
                { "modified", file.lastModified().toUTC().toString(Qt::ISODate) }, { "exists", file.isFile() } });
        }
    }
    return result;
}

bool HttpMetaCache::removeEntry(const QString& base, const QString& path)
{
    auto entry = getEntry(base, path);
    if (!entry) return false;
    // Resolve exclusively through the registered cache index, never a caller-supplied file path.
    const auto file = FS::PathCombine(m_entries[base].base_path, entry->m_relativePath);
    if (QFileInfo::exists(file) && !QFile::remove(file)) return false;
    entry->m_stale = true;
    m_entries[base].entry_list.remove(path);
    SaveEventually();
    return true;
}

auto HttpMetaCache::resolveEntry(QString base, QString resource_path, QString expected_etag) -> MetaEntryPtr
{
    resource_path = FS::RemoveInvalidPathChars(resource_path);
    if (!m_cacheDownloadArtifacts && entryKind(base, resource_path) == "artifacts") {
        // Installers may copy/extract after the download task releases its entry.
        // Retain staging files for this launcher session, never in the persistent index.
        auto entry = staleEntry(base, resource_path);
        entry->m_transient = true;
        entry->m_basePath = m_transientDownloads.path();
        entry->m_relativePath = QUuid::createUuid().toString(QUuid::WithoutBraces) + "/" + QFileInfo(resource_path).fileName();
        return entry;
    }
    auto entry = getEntry(base, resource_path);
    // it's not present? generate a default stale entry
    if (!entry) {
        return staleEntry(base, resource_path);
    }

    auto& selected_base = m_entries[base];
    QString real_path = FS::PathCombine(selected_base.base_path, resource_path);
    QFileInfo finfo(real_path);

    // is the file really there? if not -> stale
    if (!finfo.isFile() || !finfo.isReadable()) {
        // if the file doesn't exist, we disown the entry
        selected_base.entry_list.remove(resource_path);
        return staleEntry(base, resource_path);
    }

    if (!expected_etag.isEmpty() && expected_etag != entry->m_etag) {
        // if the etag doesn't match expected, we disown the entry
        selected_base.entry_list.remove(resource_path);
        return staleEntry(base, resource_path);
    }

    // if the file changed, check md5sum
    qint64 file_last_changed = finfo.lastModified().toUTC().toMSecsSinceEpoch();
    if (file_last_changed != entry->m_local_changed_timestamp) {
        QFile input(real_path);
        if (!input.open(QIODevice::ReadOnly)) {
            qWarning() << "Failed to open file" << input.fileName() << "for reading:" << input.errorString();
            return staleEntry(base, resource_path);
        }
        QString md5sum = QCryptographicHash::hash(input.readAll(), QCryptographicHash::Md5).toHex().constData();
        if (entry->m_md5sum != md5sum) {
            selected_base.entry_list.remove(resource_path);
            return staleEntry(base, resource_path);
        }

        // md5sums matched... keep entry and save the new state to file
        entry->m_local_changed_timestamp = file_last_changed;
        SaveEventually();
    }

    // Expiry requires revalidation, not loss of the existing HTTP validators.
    auto current_time = QDateTime::currentSecsSinceEpoch();
    const auto refreshed = entry->m_last_refresh > 0 ? entry->m_last_refresh : file_last_changed / 1000;
    if (entry->isExpired(qMax<qint64>(0, current_time - refreshed))) {
        entry->setStale(true);
    }

    // entry passed all the checks we cared about.
    entry->m_basePath = getBasePath(base);
    return entry;
}

auto HttpMetaCache::updateEntry(MetaEntryPtr stale_entry) -> bool
{
    if (stale_entry->m_transient) return true;
    if (!m_entries.contains(stale_entry->m_baseId)) {
        qCCritical(taskHttpMetaCacheLogC) << "Cannot add entry with unknown base:" << stale_entry->m_baseId.toLocal8Bit();
        return false;
    }

    if (stale_entry->m_stale) {
        qCCritical(taskHttpMetaCacheLogC) << "Cannot add stale entry:" << stale_entry->getFullPath().toLocal8Bit();
        return false;
    }

    m_entries[stale_entry->m_baseId].entry_list[stale_entry->m_relativePath] = stale_entry;
    SaveEventually();

    return true;
}

auto HttpMetaCache::evictEntry(MetaEntryPtr entry) -> bool
{
    if (!entry)
        return false;

    entry->m_stale = true;
    SaveEventually();
    return true;
}

// returns true on success, false otherwise
auto HttpMetaCache::evictAll() -> bool
{
    bool ret = true;
    for (QString& base : m_entries.keys()) {
        EntryMap& map = m_entries[base];
        qCDebug(taskHttpMetaCacheLogC) << "Evicting base" << base;
        for (MetaEntryPtr entry : map.entry_list) {
            if (!evictEntry(entry))
                qCWarning(taskHttpMetaCacheLogC) << "Unexpected missing cache entry" << entry->m_basePath;
        }
        map.entry_list.clear();
        // AND all return codes together so the result is true iff all runs of deletePath() are true
        if (QFileInfo::exists(map.base_path))
            ret &= FS::deletePath(map.base_path);
    }
    return ret;
}

auto HttpMetaCache::staleEntry(QString base, QString resource_path) -> MetaEntryPtr
{
    auto foo = new MetaEntry();
    foo->m_baseId = base;
    foo->m_basePath = getBasePath(base);
    foo->m_relativePath = resource_path;
    foo->m_stale = true;

    return MetaEntryPtr(foo);
}

void HttpMetaCache::addBase(QString base, QString base_root)
{
    // TODO: report error
    if (m_entries.contains(base))
        return;

    // TODO: check if the base path is valid
    EntryMap foo;
    foo.base_path = base_root;
    m_entries[base] = foo;
}

auto HttpMetaCache::getBasePath(QString base) -> QString
{
    if (m_entries.contains(base)) {
        return m_entries[base].base_path;
    }

    return {};
}

void HttpMetaCache::Load()
{
    if (m_index_file.isNull())
        return;

    QFile index(m_index_file);
    if (!index.open(QIODevice::ReadOnly))
        return;

    QJsonParseError parseError;
    QJsonDocument json = QJsonDocument::fromJson(index.readAll(), &parseError);

    // Fail if the JSON is invalid.
    if (parseError.error != QJsonParseError::NoError) {
        qCritical() << QString("Failed to parse HttpMetaCache file: %1 at offset %2")
                           .arg(parseError.errorString(), QString::number(parseError.offset))
                           .toUtf8();
        return;
    }

    // Make sure the root is an object.
    if (!json.isObject()) {
        qCritical() << "HttpMetaCache root should be an object.";
        return;
    }

    auto root = json.object();

    // check file version first
    auto version_val = root["version"].toString();
    if (version_val != "1")
        return;

    // read the entry array
    auto array = root["entries"].toArray();
    for (auto element : array) {
        auto element_obj = element.toObject();
        auto base = element_obj["base"].toString();
        if (!m_entries.contains(base))
            continue;

        auto& entrymap = m_entries[base];

        auto foo = new MetaEntry();
        foo->m_baseId = base;
        foo->m_relativePath = element_obj["path"].toString();
        foo->m_md5sum = element_obj["md5sum"].toString();
        foo->m_etag = element_obj["etag"].toString();
        foo->m_local_changed_timestamp = element_obj["last_changed_timestamp"].toDouble();
        foo->m_remote_changed_timestamp = element_obj["remote_changed_timestamp"].toString();

        foo->makeEternal(element_obj[QStringLiteral("eternal")].toBool());
        if (!foo->isEternal()) {
            foo->m_current_age = qMax<qint64>(0, element_obj["current_age"].toInteger());
            foo->m_max_age = qMax<qint64>(0, element_obj["max_age"].toInteger());
            // Version 1 indexes used the file mtime (milliseconds) before last_refresh was added.
            foo->m_last_refresh = element_obj["last_refresh"].toInteger(foo->m_local_changed_timestamp / 1000);
        }

        // presumed innocent until closer examination
        foo->m_stale = false;

        entrymap.entry_list[foo->m_relativePath] = MetaEntryPtr(foo);
    }
}

void HttpMetaCache::SaveEventually()
{
    // reset the save timer
    saveBatchingTimer.stop();
    saveBatchingTimer.start(30000);
}

void HttpMetaCache::SaveNow()
{
    if (m_index_file.isNull())
        return;

    qCDebug(taskHttpMetaCacheLogC) << "Saving metacache with" << m_entries.size() << "entries";

    QJsonObject toplevel;
    Json::writeString(toplevel, "version", "1");

    QJsonArray entriesArr;
    for (auto group : m_entries) {
        for (auto entry : group.entry_list) {
            // do not save stale entries. they are dead.
            if (entry->m_stale) {
                continue;
            }

            QJsonObject entryObj;
            Json::writeString(entryObj, "base", entry->m_baseId);
            Json::writeString(entryObj, "path", entry->m_relativePath);
            Json::writeString(entryObj, "md5sum", entry->m_md5sum);
            Json::writeString(entryObj, "etag", entry->m_etag);
            entryObj.insert("last_changed_timestamp", QJsonValue(double(entry->m_local_changed_timestamp)));
            if (!entry->m_remote_changed_timestamp.isEmpty())
                entryObj.insert("remote_changed_timestamp", QJsonValue(entry->m_remote_changed_timestamp));
            if (entry->isEternal()) {
                entryObj.insert("eternal", true);
            } else {
                entryObj.insert("current_age", QJsonValue(double(entry->m_current_age)));
                entryObj.insert("max_age", QJsonValue(double(entry->m_max_age)));
                entryObj.insert("last_refresh", entry->m_last_refresh);
            }
            entriesArr.append(entryObj);
        }
    }
    toplevel.insert("entries", entriesArr);

    try {
        Json::write(toplevel, m_index_file);
    } catch (const Exception& e) {
        qCWarning(taskHttpMetaCacheLogC) << "Error writing cache:" << e.what();
    }
}
