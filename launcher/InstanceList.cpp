// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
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

#include "InstanceList.h"
#include "StartupDiagnostics.h"
#include <QElapsedTimer>

#include <QApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QMimeData>
#include <QRegularExpression>
#include <QSet>
#include <QStack>
#include <QTimer>
#include <QUuid>
#include <filesystem>
#include <utility>

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceStore.h"
#include "InstanceOverlay.h"
#include "ExponentialSeries.h"
#include "FileSystem.h"

#include "InstanceTask.h"
#include "cli/ScopedUserInteraction.h"
#include "NullInstance.h"
#include "WatchLock.h"
#include "minecraft/MinecraftInstance.h"
#include "VanillaInstance.h"
#include "server/ServerInstance.h"
#include "settings/INISettingsObject.h"
#include "settings/JSONSettingsObject.h"
#include "settings/Setting.h"

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

const static int GROUP_FILE_FORMAT_VERSION = 1;

namespace {
QString prismRoot(const QString& path)
{
    if (path.trimmed().isEmpty())
        return {};
    auto root = InstanceStoreRegistry::normalizePath(path);
    const auto* app = qobject_cast<Application*>(QCoreApplication::instance());
    if (app && app->instanceStores()) {
        for (const auto& store : app->instanceStores()->stores()) {
            if (store.isPrism() && store.canonicalPath == root && (!store.enabled || !store.writable))
                return store.enabled ? QDir(root).canonicalPath() : QString{};
        }
    }
    QDir().mkpath(root);
    return QDir(root).canonicalPath();
}
}  // namespace

InstanceList::InstanceList(SettingsObject* settings, const QString& instDir, QObject* parent)
    : InstanceList(settings, QStringList{ instDir }, parent)
{
}

InstanceList::InstanceList(SettingsObject* settings, const QStringList& instDirs, QObject* parent)
    : QAbstractListModel(parent), m_globalSettings(settings)
{
    resumeWatch();

    // Create and normalize every configured root. The first root remains the
    // primary root for staging and Luna-specific alias metadata.
    for (const auto& instDir : instDirs) {
        const auto normalized = prismRoot(instDir);
        if (!normalized.isEmpty() && !m_instDirs.contains(normalized))
            m_instDirs.append(normalized);
    }
    if (m_instDirs.isEmpty() && instDirs.isEmpty()) {
        const auto fallback = QDir::current().absoluteFilePath(QStringLiteral("instances"));
        QDir::current().mkpath(fallback);
        m_instDirs.append(QDir(fallback).canonicalPath());
    }

    connect(this, &InstanceList::instancesChanged, this, &InstanceList::providerUpdated);

    m_instDir = m_instDirs.value(0);
    m_watcher = new QFileSystemWatcher(this);
    auto* refresh = new QTimer(this);
    refresh->setSingleShot(true);
    refresh->setInterval(100);
    connect(refresh, &QTimer::timeout, this, &InstanceList::instancesChanged);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, refresh, [refresh] { refresh->start(); });
    connect(m_watcher, &QFileSystemWatcher::fileChanged, refresh, [refresh] { refresh->start(); });
    for (const auto& root : m_instDirs)
        m_watcher->addPath(root);

    // Editing instance.cfg does not necessarily change the store directory.
    // Coalesce atomic replacements and refresh only the affected models.
    m_configWatcher = new QFileSystemWatcher(this);
    auto* configs = new QTimer(this);
    configs->setSingleShot(true);
    configs->setInterval(150);
    connect(m_configWatcher, &QFileSystemWatcher::fileChanged, configs, [this, configs](const QString& path) {
        m_pendingConfigs.insert(path);
        if (!configs->isActive())
            configs->start();
    });
    connect(configs, &QTimer::timeout, this, [this] {
        for (const auto& path : std::exchange(m_pendingConfigs, QSet<QString>{})) {
            auto* instance = getInstanceById(m_configOwners.value(path));
            if (!instance)
                continue;
            if (!QFileInfo::exists(path)) {
                emit instancesChanged();
                continue;
            }
            if (!m_configWatcher->files().contains(path))
                m_configWatcher->addPath(path);
            auto* ini = dynamic_cast<INISettingsObject*>(instance->m_settings.get());
            if (ini && ini->filePath() == path && ini->refreshInstanceConfig())
                propertiesChanged(instance);
        }
    });
}

InstanceList::~InstanceList() {}

const SettingsObject* InstanceList::settingsSignalsAt(int i) const
{
    return at(i)->m_settings.get();
}

void InstanceList::setVanillaStores(const QList<QPair<QString, QString>>& stores)
{
    m_vanillaStores = stores;
    m_dirty = true;
}

void InstanceList::setPrismStores(const QStringList& stores)
{
    QStringList normalized;
    for (const auto& path : stores) {
        const auto canonical = prismRoot(path);
        if (!canonical.isEmpty() && !normalized.contains(canonical))
            normalized.append(canonical);
    }
    if (normalized == m_instDirs)
        return;
    for (const auto& path : m_instDirs)
        m_watcher->removePath(path);
    m_instDirs = normalized;
    m_instDir = m_instDirs.value(0);
    for (const auto& path : m_instDirs)
        m_watcher->addPath(path);
    loadList();
}

Qt::DropActions InstanceList::supportedDragActions() const
{
    return Qt::MoveAction;
}

Qt::DropActions InstanceList::supportedDropActions() const
{
    return Qt::MoveAction;
}

bool InstanceList::canDropMimeData(const QMimeData* data,
                                   [[maybe_unused]] Qt::DropAction action,
                                   [[maybe_unused]] int row,
                                   [[maybe_unused]] int column,
                                   [[maybe_unused]] const QModelIndex& parent) const
{
    if (data && data->hasFormat("application/x-instanceid")) {
        return true;
    }
    return false;
}

bool InstanceList::dropMimeData(const QMimeData* data,
                                [[maybe_unused]] Qt::DropAction action,
                                [[maybe_unused]] int row,
                                [[maybe_unused]] int column,
                                [[maybe_unused]] const QModelIndex& parent)
{
    if (data && data->hasFormat("application/x-instanceid")) {
        return true;
    }
    return false;
}

QStringList InstanceList::mimeTypes() const
{
    auto types = QAbstractListModel::mimeTypes();
    types.push_back("application/x-instanceid");
    return types;
}

QMimeData* InstanceList::mimeData(const QModelIndexList& indexes) const
{
    auto mimeData = QAbstractListModel::mimeData(indexes);
    if (indexes.size() == 1) {
        auto instanceId = data(indexes[0], InstanceIDRole).toString();
        mimeData->setData("application/x-instanceid", instanceId.toUtf8());
    }
    return mimeData;
}

QStringList InstanceList::getLinkedInstancesById(const QString& id) const
{
    QStringList linkedInstances;
    for (auto& inst : m_instances) {
        if (inst->isLinkedToInstanceId(id))
            linkedInstances.append(inst->id());
    }
    return linkedInstances;
}

int InstanceList::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid())
        return 0;
    return count();
}

QModelIndex InstanceList::index(int row, int column, const QModelIndex& parent) const
{
    Q_UNUSED(parent);
    if (row < 0 || row >= count())
        return QModelIndex();
    return createIndex(row, column, m_instances.at(row).get());
}

QVariant InstanceList::data(const QModelIndex& index, int role) const
{
    if (!index.isValid()) {
        return QVariant();
    }
    BaseInstance* pdata = static_cast<BaseInstance*>(index.internalPointer());
    switch (role) {
        case InstancePointerRole: {
            QVariant v = QVariant::fromValue((void*)pdata);
            return v;
        }
        case InstanceIDRole: {
            return pdata->id();
        }
        case Qt::EditRole:
        case Qt::DisplayRole: {
            return pdata->name();
        }
        case Qt::AccessibleTextRole: {
            return tr("%1 Instance").arg(pdata->name());
        }
        case Qt::ToolTipRole: {
            return pdata->instanceRoot();
        }
        case Qt::DecorationRole: {
            return pdata->iconKey();
        }
        // HACK: see InstanceView.h in gui!
        case GroupRole: {
            return getInstanceGroup(pdata->id());
        }
        default:
            break;
    }
    return QVariant();
}

bool InstanceList::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if (!index.isValid()) {
        return false;
    }
    if (role != Qt::EditRole) {
        return false;
    }
    BaseInstance* pdata = static_cast<BaseInstance*>(index.internalPointer());
    auto newName = value.toString();
    if (pdata->name() == newName) {
        return true;
    }
    pdata->setName(newName);
    return true;
}

Qt::ItemFlags InstanceList::flags(const QModelIndex& index) const
{
    Qt::ItemFlags f;
    if (index.isValid()) {
        f |= (Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        auto* instance = static_cast<BaseInstance*>(index.internalPointer());
        if (instance->canEdit())
            f |= Qt::ItemIsEditable;
    }
    return f;
}

GroupId InstanceList::getInstanceGroup(const InstanceId& id) const
{
    auto inst = getInstanceById(id);
    if (!inst) {
        return GroupId();
    }
    auto iter = m_instanceGroupIndex.find(inst->id());
    if (iter != m_instanceGroupIndex.end()) {
        return *iter;
    }
    const auto foreign = m_foreignGroupIndex.constFind(inst->id());
    if (foreign != m_foreignGroupIndex.constEnd())
        return *foreign;
    return GroupId();
}

void InstanceList::setInstanceGroup(const InstanceId& id, GroupId name)
{
    if (name.isEmpty() && !name.isNull())
        name = QString();

    auto inst = getInstanceById(id);
    if (!inst || !isInstanceWritable(id) || !m_groupFiles.contains(groupRoot(id))) {
        qDebug() << "Cannot set group for missing, invalid or read-only store";
        return;
    }

    bool changed = false;
    auto iter = m_instanceGroupIndex.find(inst->id());
    if (iter != m_instanceGroupIndex.end()) {
        if (*iter != name) {
            decreaseGroupCount(*iter);
            *iter = name;
            changed = true;
        }
    } else {
        changed = true;
        m_instanceGroupIndex[id] = name;
    }

    if (changed) {
        increaseGroupCount(name);
        auto idx = getInstIndex(inst);
        saveGroupList();
        emit dataChanged(index(idx), index(idx), { GroupRole });
    }
}

QStringList InstanceList::getGroups()
{
    return m_groupNameCache.keys();
}

void InstanceList::deleteGroup(const GroupId& name)
{
    bool removed = false;
    qDebug() << "Delete group" << name;
    for (auto& instance : m_instances) {
        const QString& instID = instance->id();
        const QString instGroupName = getInstanceGroup(instID);
        if (instGroupName == name && isInstanceWritable(instID)) {
            decreaseGroupCount(name);
            m_instanceGroupIndex.remove(instID);
            qDebug() << "Remove" << instID << "from group" << name;
            removed = true;
            auto idx = getInstIndex(instance.get());
            if (idx >= 0)
                emit dataChanged(index(idx), index(idx), { GroupRole });
        }
    }
    if (removed)
        saveGroupList();
}

void InstanceList::renameGroup(const QString& src, const QString& dst)
{
    if (m_collapsedGroups.contains(src))
        m_collapsedGroups.insert(dst);

    bool modified = false;
    qDebug() << "Rename group" << src << "to" << dst;
    for (auto& instance : m_instances) {
        const QString& instID = instance->id();
        const QString instGroupName = getInstanceGroup(instID);
        if (instGroupName == src && isInstanceWritable(instID)) {
            decreaseGroupCount(src);
            m_instanceGroupIndex[instID] = dst;
            increaseGroupCount(dst);
            qDebug() << "Set" << instID << "group to" << dst;
            modified = true;
            auto idx = getInstIndex(instance.get());
            if (idx >= 0)
                emit dataChanged(index(idx), index(idx), { GroupRole });
        }
    }
    if (modified)
        saveGroupList();
}

bool InstanceList::isGroupCollapsed(const QString& group)
{
    return m_collapsedGroups.contains(group);
}

bool InstanceList::removeInstanceFiles(BaseInstance* instance, QString* trashPath)
{
    // Windows cannot move a directory while a watcher holds a child directory open.
    const auto root = instance->instanceRoot();
    const auto config = m_configOwners.key(instance->id());
    if (!config.isEmpty()) {
        m_pendingConfigs.remove(config);
        m_configOwners.remove(config);
        m_configWatcher->removePath(config);
    }
    emit instanceRemovalStarting(instance);
    if (trashPath ? FS::trash(root, trashPath) : FS::deletePath(root))
        return true;

    if (!config.isEmpty()) {
        m_configOwners.insert(config, instance->id());
        m_configWatcher->addPath(config);
    }
    emit instanceRemovalFailed(instance);
    return false;
}

bool InstanceList::trashInstance(const InstanceId& id)
{
    auto inst = getInstanceById(id);
    if (!inst || !isInstanceWritable(id)) {
        qWarning() << "Cannot trash instance" << id << ". No such instance is present (deleted externally?).";
        return false;
    }

    const auto cachedGroupId = m_instanceGroupIndex.value(id);

    qDebug() << "Will trash instance" << id;
    QString trashedLoc;

    if (!removeInstanceFiles(inst, &trashedLoc)) {
        qWarning() << "Trash of instance" << id << "has not been completely successful...";
        return false;
    }

    if (m_instanceGroupIndex.remove(id)) {
        decreaseGroupCount(cachedGroupId);
        saveGroupList();
    }

    qDebug() << "Instance" << id << "has been trashed by the launcher.";
    m_trashHistory.push({ id, inst->instanceRoot(), trashedLoc, cachedGroupId });

    // Also trash all of its shortcuts; we remove the shortcuts if trash fails since it is invalid anyway
    for (const auto& [name, filePath, target] : inst->shortcuts()) {
        if (!FS::trash(filePath, &trashedLoc)) {
            qWarning() << "Trash of shortcut" << name << "at path" << filePath << "for instance" << id
                       << "has not been successful, trying to delete it instead...";
            if (!FS::deletePath(filePath)) {
                qWarning() << "Deletion of shortcut" << name << "at path" << filePath << "for instance" << id
                           << "has not been successful, given up...";
            } else {
                qDebug() << "Shortcut" << name << "at path" << filePath << "for instance" << id << "has been deleted by the launcher.";
            }
            continue;
        }
        qDebug() << "Shortcut" << name << "at path" << filePath << "for instance" << id << "has been trashed by the launcher.";
        m_trashHistory.top().shortcuts.append({ { name, filePath, target }, trashedLoc });
    }

    return true;
}

bool InstanceList::trashedSomething() const
{
    return !m_trashHistory.empty();
}

bool InstanceList::undoTrashInstance()
{
    if (m_trashHistory.empty()) {
        qWarning() << "Nothing to recover from trash.";
        return true;
    }

    if (!writableRoot(QFileInfo(m_trashHistory.top().path).absoluteDir().canonicalPath()))
        return false;
    auto top = m_trashHistory.pop();

    while (QDir(top.path).exists()) {
        top.id += "1";
        top.path += "1";
    }

    if (!QFile(top.trashPath).rename(top.path)) {
        qWarning() << "Moving" << top.trashPath << "back to" << top.path << "failed!";
        return false;
    }
    qDebug() << "Moving" << top.trashPath << "back to" << top.path;

    bool ok = true;
    for (const auto& [data, trashPath] : top.shortcuts) {
        if (QDir(data.filePath).exists()) {
            // Don't try to append 1 here as the shortcut may have suffixes like .app, just warn and skip it
            qWarning() << "Shortcut" << trashPath << "original directory" << data.filePath << "already exists!";
            ok = false;
            continue;
        }
        if (!QFile(trashPath).rename(data.filePath)) {
            qWarning() << "Moving shortcut from" << trashPath << "back to" << data.filePath << "failed!";
            ok = false;
            continue;
        }
        qDebug() << "Moving shortcut from" << trashPath << "back to" << data.filePath;
    }

    loadList();
    for (const auto& item : m_instances) {
        if (QFileInfo(item->instanceRoot()) == QFileInfo(top.path)) {
            top.id = item->id();
            break;
        }
    }
    m_instanceGroupIndex[top.id] = top.groupName;
    increaseGroupCount(top.groupName);

    saveGroupList();
    emit instancesChanged();
    return ok;
}

void InstanceList::deleteInstance(const InstanceId& id)
{
    auto inst = getInstanceById(id);
    if (!inst || !isInstanceWritable(id)) {
        qWarning() << "Cannot delete instance" << id << ". No such instance is present (deleted externally?).";
        return;
    }

    const auto cachedGroupId = m_instanceGroupIndex.value(id);

    qDebug() << "Will delete instance" << id;
    if (!removeInstanceFiles(inst, nullptr)) {
        qWarning() << "Deletion of instance" << id << "has not been completely successful...";
        return;
    }

    if (m_instanceGroupIndex.remove(id)) {
        decreaseGroupCount(cachedGroupId);
        saveGroupList();
    }

    qDebug() << "Instance" << id << "has been deleted by the launcher.";

    for (const auto& [name, filePath, target] : inst->shortcuts()) {
        if (!FS::deletePath(filePath)) {
            qWarning() << "Deletion of shortcut" << name << "at path" << filePath << "for instance" << id << "has not been successful...";
            continue;
        }
        qDebug() << "Shortcut" << name << "at path" << filePath << "for instance" << id << "has been deleted by the launcher.";
    }
}

static QMap<InstanceId, InstanceLocator> getIdMapping(const std::vector<std::unique_ptr<BaseInstance>>& list)
{
    QMap<InstanceId, InstanceLocator> out;
    int i = 0;
    for (auto& item : list) {
        auto id = item->id();
        if (out.contains(id)) {
            qWarning() << "Duplicate ID" << id << "in instance list";
        }
        out[id] = std::make_pair(item.get(), i);
        i++;
    }
    return out;
}

QList<InstanceId> InstanceList::discoverInstances()
{
    QList<InstanceId> out;
    // Retain the ID assigned to the second copy even if the first store goes offline.
    // Store only hashes of the locations, never absolute paths in shared group data.
    loadGroupList();
    bool aliasesChanged = false;
    m_prismAliasPaths.clear();
    m_instanceRoots.clear();
    m_vanillaDescriptors.clear();
    m_foreignGroupIndex.clear();
    instanceSet.clear();
    for (const auto& root : m_instDirs) {
        qInfo() << "Discovering instances in" << root;
        QDirIterator iter(root, QDir::Dirs | QDir::NoDot | QDir::NoDotDot | QDir::Readable | QDir::Hidden, QDirIterator::FollowSymlinks);
        while (iter.hasNext()) {
            QString subDir = iter.next();
            QFileInfo dirInfo(subDir);
            if (!QFileInfo(FS::PathCombine(subDir, "instance.cfg")).exists())
                continue;
            // if it is a symlink, ignore it if it goes to the instance folder
            if (dirInfo.isSymLink()) {
                QFileInfo targetInfo(dirInfo.symLinkTarget());
                QFileInfo instDirInfo(root);
                if (targetInfo.canonicalPath() == instDirInfo.canonicalFilePath()) {
                    qDebug() << "Ignoring symlink" << subDir << "that leads into the instances folder";
                    continue;
                }
            }
            auto id = dirInfo.fileName();
            const auto alias = QStringLiteral("prism-") + QString::fromLatin1(
                QCryptographicHash::hash(dirInfo.absoluteFilePath().toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
            if (m_instanceRoots.contains(id) || m_prismAliases.contains(alias)) {
                if (!m_prismAliases.contains(alias)) {
                    m_prismAliases.insert(alias);
                    aliasesChanged = true;
                }
                id = alias;
                if (m_instanceRoots.contains(id)) {
                    qWarning() << "Conflicting instance alias" << id << "in" << subDir;
                    continue;
                }
                m_prismAliasPaths.insert(id, subDir);
            }
            out.append(id);
            m_instanceRoots.insert(id, root);
            instanceSet.insert(id);
        }
    }
    for (const auto& [storeId, storeRoot] : m_vanillaStores) {
        for (const auto& descriptor : VanillaCompatibleProvider::scan(storeId, storeRoot)) {
            if (instanceSet.contains(descriptor.stableId)) {
                qWarning() << "Ignoring duplicate vanilla instance ID" << descriptor.stableId;
                continue;
            }
            out.append(descriptor.stableId);
            m_instanceRoots.insert(descriptor.stableId, storeRoot);
            m_vanillaDescriptors.insert(descriptor.stableId, descriptor);
            if (!descriptor.group.isEmpty())
                m_foreignGroupIndex.insert(descriptor.stableId, descriptor.group);
            instanceSet.insert(descriptor.stableId);
        }
    }
    indexGroups();
    m_instancesProbed = true;
    if (aliasesChanged)
        saveGroupList();
    return out;
}

InstanceList::InstListError InstanceList::loadList()
{
    const auto oldGroups = m_instanceGroupIndex;
    const auto oldCollapsed = m_collapsedGroups;
    auto existingIds = getIdMapping(m_instances);

    std::vector<std::unique_ptr<BaseInstance>> newList;

    QElapsedTimer timer;
    timer.start();
    const auto discovered = discoverInstances();
    const auto scanMs = timer.restart();
    for (const auto& id : discovered) {
        if (existingIds.contains(id)) {
            auto* existing = existingIds.value(id).first;
            const auto expectedRoot = m_vanillaDescriptors.contains(id)
                ? m_vanillaDescriptors.value(id).root
                : m_prismAliasPaths.value(id, FS::PathCombine(m_instanceRoots.value(id), id));
            const auto canonicalExisting = QFileInfo(existing->instanceRoot()).canonicalFilePath();
            const auto canonicalExpected = QFileInfo(expectedRoot).canonicalFilePath();
            if (canonicalExisting == canonicalExpected ||
                (canonicalExisting.isEmpty() && QDir::cleanPath(existing->instanceRoot()) == QDir::cleanPath(expectedRoot))) {
                if (auto* ini = dynamic_cast<INISettingsObject*>(existing->m_settings.get()))
                    ini->setStoreReadOnly(!isInstanceWritable(id));
                existingIds.remove(id);
                continue;
            }

            qInfo() << "Instance root changed, reloading" << id << "from" << existing->instanceRoot() << "to" << expectedRoot;
            if (auto instPtr = loadInstance(id, m_instanceRoots.value(id)))
                newList.push_back(std::move(instPtr));
            continue;
        }

        std::unique_ptr<BaseInstance> instPtr = loadInstance(id, m_instanceRoots.value(id));
        if (instPtr) {
            newList.push_back(std::move(instPtr));
        }
    }

    // TODO: looks like a general algorithm with a few specifics inserted. Do something about it.
    if (!existingIds.isEmpty()) {
        // get the list of removed instances and sort it by their original index, from last to first
        auto deadList = existingIds.values();
        auto orderSortPredicate = [](const InstanceLocator& a, const InstanceLocator& b) -> bool { return a.second > b.second; };
        std::sort(deadList.begin(), deadList.end(), orderSortPredicate);
        // remove the contiguous ranges of rows
        int front_bookmark = -1;
        int back_bookmark = -1;
        int currentItem = -1;
        auto removeNow = [this, &front_bookmark, &back_bookmark, &currentItem]() {
            beginRemoveRows(QModelIndex(), front_bookmark, back_bookmark);
            m_instances.erase(m_instances.begin() + front_bookmark, m_instances.begin() + back_bookmark + 1);
            endRemoveRows();
            front_bookmark = -1;
            back_bookmark = currentItem;
        };
        for (auto& removedItem : deadList) {
            auto instPtr = removedItem.first;
            instPtr->invalidate();
            currentItem = removedItem.second;
            if (back_bookmark == -1) {
                // no bookmark yet
                back_bookmark = currentItem;
            } else if (currentItem == front_bookmark - 1) {
                // part of contiguous sequence, continue
            } else {
                // seam between previous and current item
                removeNow();
            }
            front_bookmark = currentItem;
        }
        if (back_bookmark != -1) {
            removeNow();
        }
    }
    const auto loadMs = timer.restart();
    if (newList.size()) {
        add(newList);
    }
    const auto addMs = timer.restart();
    QMap<QString, QString> configs;
    QStringList newWatches;
    for (const auto& item : m_instances) {
        if (auto* ini = dynamic_cast<INISettingsObject*>(item->m_settings.get())) {
            const auto path = ini->filePath();
            configs.insert(path, item->id());
            if (!m_configOwners.contains(path))
                newWatches.append(path);
        }
    }
    if (!newWatches.isEmpty())
        m_configWatcher->addPaths(newWatches);
    for (auto it = m_configOwners.cbegin(); it != m_configOwners.cend(); ++it) {
        if (!configs.contains(it.key()))
            m_configWatcher->removePath(it.key());
    }
    m_configOwners.swap(configs);
    if (StartupDiagnostics::enabled())
        qInfo() << "[Startup][Instances] scan ms" << scanMs << "load ms" << loadMs << "add ms" << addMs << "watch ms" << timer.elapsed();
    qInfo() << "Instance list loaded:" << count() << "instances";
    if (oldGroups != m_instanceGroupIndex || oldCollapsed != m_collapsedGroups) {
        for (int i = 0; i < count(); ++i) {
            const auto id = at(i)->id();
            if (oldGroups.value(id) != m_instanceGroupIndex.value(id))
                emit dataChanged(index(i), index(i), { GroupRole });
        }
        emit groupsChanged(QSet<QString>(m_groupNameCache.keyBegin(), m_groupNameCache.keyEnd()));
    }
    m_dirty = false;
    updateTotalPlayTime();
    return NoError;
}

void InstanceList::updateTotalPlayTime()
{
    totalPlayTime = 0;
    for (const auto& itr : m_instances) {
        totalPlayTime += itr->totalTimePlayed();
    }
}

void InstanceList::saveNow()
{
    for (auto& item : m_instances) {
        item->saveNow();
    }
}

namespace {
QString normalizedInstanceUuid(const QString& value)
{
    // QUuid::fromString expects separators on older Qt versions. Prism stores Id128.
    static const QRegularExpression compact(QStringLiteral("^[0-9a-fA-F]{32}$"));
    const auto uuid = compact.match(value).hasMatch() ? QUuid::fromRfc4122(QByteArray::fromHex(value.toLatin1()))
                                                     : QUuid::fromString(value);
    return uuid.isNull() ? QString() : uuid.toString(QUuid::Id128);
}
}  // namespace

void InstanceList::add(std::vector<std::unique_ptr<BaseInstance>>& t)
{
    // Removed instances have already left the model, so a move retains its UUID.
    // A manual copy discovered later must never take over a live shortcut.
    QSet<QString> claimed;
    QSet<QString> configs;
    const auto withConfig = [](BaseInstance* instance, auto visit) {
        // Do not call settings(): that also loads unrelated game settings.
        if (auto* ini = dynamic_cast<INISettingsObject*>(instance->m_settings.get()))
            visit(*ini);
        else if (auto* json = dynamic_cast<JSONSettingsObject*>(instance->m_settings.get()))
            visit(*json);
    };
    for (const auto& existing : m_instances) {
        if (!existing->uuid().isEmpty())
            claimed.insert(existing->uuid());
        withConfig(existing.get(), [&](auto& settings) { configs.insert(QFileInfo(settings.filePath()).canonicalFilePath()); });
    }
    // With two offline copies and no live owner, scan order cannot establish
    // which directory an existing shortcut was meant to launch.
    QHash<QString, int> incoming;
    for (const auto& instance : t) {
        withConfig(instance.get(), [&](auto& settings) {
            const auto path = QFileInfo(settings.filePath()).canonicalFilePath();
            if (!path.isEmpty() && configs.contains(path)) {
                qWarning() << "Shared instance configuration; using legacy ID for" << instance->id();
                instance->m_ambiguousShortcutOwner = true;
                return;
            }
            configs.insert(path);
            instance->m_uuid = normalizedInstanceUuid(settings.instanceUuid());
            if (!instance->m_uuid.isEmpty())
                ++incoming[instance->m_uuid];
        });
    }
    for (const auto& instance : t) {
        if (instance->m_ambiguousShortcutOwner)
            continue;
        auto& uuid = instance->m_uuid;
        const bool duplicate = claimed.contains(uuid);
        if (!duplicate && incoming.value(uuid) > 1) {
            qWarning() << "Ambiguous instance UUID; using legacy ID for" << instance->id();
            instance->m_ambiguousShortcutOwner = true;
            uuid.clear();
            continue;
        }
        if (uuid.isEmpty() || duplicate) {
            if (duplicate)
                qWarning() << "Duplicate instance UUID; assigning a new identity to" << instance->id();
            do {
                uuid = QUuid::createUuid().toString(QUuid::Id128);
            } while (claimed.contains(uuid) || incoming.contains(uuid) || instanceSet.contains(uuid));
            bool saved = false;
            withConfig(instance.get(), [&](auto& settings) { saved = settings.assignInstanceUuid(uuid, duplicate); });
            if (!saved) {
                qWarning() << "Cannot persist instance UUID; using legacy ID for" << instance->id();
                instance->m_ambiguousShortcutOwner = duplicate;
                uuid.clear();
                continue;
            }
        }
        claimed.insert(uuid);
    }

    beginInsertRows(QModelIndex(), count(), static_cast<int>(count() + t.size() - 1));
    for (auto& ptr : t) {
        m_instances.push_back(std::move(ptr));
        connect(m_instances.back().get(), &BaseInstance::propertiesChanged, this, &InstanceList::propertiesChanged);
    }
    endInsertRows();
}

void InstanceList::resumeWatch()
{
    if (m_watchLevel > 0) {
        qWarning() << "Bad suspend level resume in instance list";
        return;
    }
    m_watchLevel++;
    if (m_watchLevel > 0 && m_dirty) {
        loadList();
    }
}

void InstanceList::suspendWatch()
{
    m_watchLevel--;
}

void InstanceList::providerUpdated()
{
    m_dirty = true;
    if (m_watchLevel == 1) {
        loadList();
    }
}

BaseInstance* InstanceList::getInstanceById(QString instId) const
{
    if (instId.isEmpty())
        return nullptr;
    for (auto& inst : m_instances) {
        if (inst->id() == instId) {
            return inst.get();
        }
    }
    return nullptr;
}

BaseInstance* InstanceList::getInstanceByIdOrUuid(const QString& reference) const
{
    const bool explicitUuid = hasUuidPrefix(reference);
    if (!explicitUuid) {
        if (auto* instance = getInstanceById(reference))
            return instance;
    }
    const auto value = explicitUuid ? reference.mid(5) : reference;
    // QUuid::fromString also accepts braces and can ignore trailing input.
    static const QRegularExpression syntax(QRegularExpression::anchoredPattern(
        QStringLiteral("[0-9a-fA-F]{32}|[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}")));
    if (!syntax.match(value).hasMatch())
        return nullptr;
    const auto uuid = normalizedInstanceUuid(value);
    if (!uuid.isEmpty()) {
        for (const auto& instance : m_instances) {
            if (instance->uuid() == uuid)
                return instance.get();
        }
    }
    return nullptr;
}

BaseInstance* InstanceList::getInstanceByManagedName(const QString& managed_name) const
{
    if (managed_name.isEmpty())
        return {};

    for (auto& instance : m_instances) {
        if (instance->getManagedPackName() == managed_name)
            return instance.get();
    }

    return {};
}

QModelIndex InstanceList::getInstanceIndexById(const QString& id) const
{
    return index(getInstIndex(getInstanceById(id)));
}

int InstanceList::getInstIndex(BaseInstance* inst) const
{
    int count = this->count();
    for (int i = 0; i < count; i++) {
        if (inst == m_instances.at(i).get()) {
            return i;
        }
    }
    return -1;
}

void InstanceList::propertiesChanged(BaseInstance* inst)
{
    int i = getInstIndex(inst);
    if (i != -1) {
        emit dataChanged(index(i), index(i));
        updateTotalPlayTime();
    }
}

std::unique_ptr<BaseInstance> InstanceList::loadInstance(const InstanceId& id, const QString& instanceRoot)
{
    const auto root = instanceRoot.isEmpty() ? m_instanceRoots.value(id, m_instDir) : instanceRoot;
    // Reuse this scan's descriptor instead of rescanning all stores per instance.
    const auto descriptor = m_vanillaDescriptors.constFind(id);
    if (descriptor != m_vanillaDescriptors.cend()) {
        const auto settingsPath = QDir(descriptor->root).filePath(QStringLiteral("luna.settings.json"));
        auto settings = std::make_unique<JSONSettingsObject>(settingsPath);
        return std::make_unique<VanillaInstance>(m_globalSettings, std::move(settings), descriptor.value());
    }
    auto instancePath = m_prismAliasPaths.value(id, FS::PathCombine(root, id));
    auto instanceSettings = std::make_unique<INISettingsObject>(FS::PathCombine(instancePath, "instance.cfg"));
    std::unique_ptr<BaseInstance> inst;

    instanceSettings->setStoreReadOnly(!isInstanceWritable(id));
    instanceSettings->registerSetting("InstanceType", "");

    QString inst_type = instanceSettings->get("InstanceType").toString();

    // NOTE: Some launcher versions didn't save the InstanceType properly. We will just bank on the probability that this is probably a
    // OneSix instance
    if (inst_type == "OneSix" || inst_type.isEmpty()) {
        inst.reset(new MinecraftInstance(m_globalSettings, std::move(instanceSettings), instancePath));
    } else if (inst_type == "Server") {
        // Luna feature: keep server instances loadable after upstream syncs.
        inst.reset(new ServerInstance(m_globalSettings, std::move(instanceSettings), instancePath));
    } else {
        inst.reset(new NullInstance(m_globalSettings, std::move(instanceSettings), instancePath));
    }
    if (m_prismAliasPaths.contains(id))
        inst->m_storeInstanceId = id;

    auto shortcut = inst->shortcuts();
    if (!shortcut.isEmpty())
        qDebug() << "Loaded" << shortcut.size() << "shortcut(s) for instance" << inst->name();

    return inst;
}

void InstanceList::increaseGroupCount(const QString& group)
{
    if (group.isEmpty())
        return;

    ++m_groupNameCache[group];
}

void InstanceList::decreaseGroupCount(const QString& group)
{
    if (group.isEmpty())
        return;

    if (--m_groupNameCache[group] < 1) {
        m_groupNameCache.remove(group);
        m_collapsedGroups.remove(group);
    }
}

bool InstanceList::writableRoot(const QString& root) const
{
    if (root.isEmpty())
        return false;
    const auto* app = qobject_cast<Application*>(QCoreApplication::instance());
    if (app && app->instanceStores()) {
        for (const auto& store : app->instanceStores()->stores()) {
            if (store.isPrism() && store.canonicalPath == root)
                return store.enabled && store.writable;
        }
    }
    return m_instDirs.contains(root);
}

bool InstanceList::isInstanceWritable(const QString& id) const
{
    return m_vanillaDescriptors.contains(id) || writableRoot(m_instanceRoots.value(id));
}

QString InstanceList::groupRoot(const QString& id) const
{
    // Vanilla providers have no Prism group file; their overrides belong to Luna.
    return m_vanillaDescriptors.contains(id) ? m_instDir : m_instanceRoots.value(id);
}

QString InstanceList::groupMember(const QString& id) const
{
    return m_prismAliasPaths.contains(id) ? QFileInfo(m_prismAliasPaths.value(id)).fileName() : id;
}

void InstanceList::loadGroupList()
{
    m_groupFiles.clear();
    const auto watched = m_watcher->files();
    QStringList active;
    for (const auto& root : m_instDirs) {
        const auto path = QDir(root).filePath("instgroups.json");
        if (!QFileInfo::exists(path)) {
            m_groupFiles.insert(root, QJsonObject{});
            continue;
        }
        active.append(path);
        if (!watched.contains(path))
            m_watcher->addPath(path);
        try {
            const auto file = QJsonDocument::fromJson(FS::read(path)).object();
            if (file.value("formatVersion").toVariant().toInt() != GROUP_FILE_FORMAT_VERSION || !file.value("groups").isObject()) {
                qWarning() << "Not overwriting invalid or unsupported group file" << path;
                continue;
            }
            m_groupFiles.insert(root, file);
            if (root == m_instDir) {
                for (const auto& alias : file.value("prismAliases").toArray()) {
                    if (alias.toString().startsWith("prism-"))
                        m_prismAliases.insert(alias.toString());
                }
            }
        } catch (const FS::FileSystemException& e) {
            qWarning() << "Cannot read instance groups" << path << e.cause();
        }
    }
    for (const auto& path : watched) {
        if (!active.contains(path))
            m_watcher->removePath(path);
    }
    m_groupsLoaded = true;
}

void InstanceList::indexGroups()
{
    m_groupNameCache.clear();
    m_instanceGroupIndex.clear();
    m_collapsedGroups.clear();
    QMap<QString, QMap<QString, QString>> members;
    for (const auto& id : instanceSet)
        members[groupRoot(id)].insert(groupMember(id), id);
    for (const auto& root : m_instDirs) {
        const auto file = m_groupFiles.value(root);
        const auto groups = file.value("groups").toObject();
        for (auto it = groups.begin(); it != groups.end(); ++it) {
            const auto group = it.value().toObject();
            if (it.key().isEmpty() || !group.value("instances").isArray())
                continue;
            if (group.value("hidden").toBool())
                m_collapsedGroups.insert(it.key());
            for (const auto& value : group.value("instances").toArray()) {
                const auto id = members[root].value(value.toString());
                if (!id.isEmpty())
                    m_instanceGroupIndex.insert(id, it.key());
            }
        }
        if (file.value("ungrouped").toObject().value("hidden").toBool())
            m_collapsedGroups.insert(QString());
    }
    for (const auto& group : std::as_const(m_instanceGroupIndex))
        increaseGroupCount(group);
    m_savedGroups = m_instanceGroupIndex;
    m_savedCollapsed = m_collapsedGroups;
}

void InstanceList::saveGroupList()
{
    if (!m_instancesProbed)
        return;
    // Patch only changed memberships. Preserve Prism group icons, unknown fields,
    // and members that were temporarily unavailable during discovery.
    QMap<QString, QMap<QString, QString>> changes;
    for (const auto& id : instanceSet) {
        if (m_savedGroups.value(id) != m_instanceGroupIndex.value(id))
            changes[groupRoot(id)].insert(groupMember(id), m_instanceGroupIndex.value(id));
    }
    bool failed = false;
    const auto toggled = (m_savedCollapsed - m_collapsedGroups) | (m_collapsedGroups - m_savedCollapsed);
    for (const auto& root : m_instDirs) {
        if (!writableRoot(root) || !m_groupFiles.contains(root))
            continue;
        auto file = m_groupFiles.value(root);
        auto groups = file.value("groups").toObject();
        const auto updates = changes.value(root);
        for (const auto& name : groups.keys()) {
            auto group = groups.value(name).toObject();
            if (!group.value("instances").isArray())
                continue;
            auto ids = group.value("instances").toArray();
            const auto size = ids.size();
            for (auto i = size; i > 0; --i) {
                if (updates.contains(ids.at(i - 1).toString()))
                    ids.removeAt(i - 1);
            }
            if (size && ids.isEmpty()) {
                groups.remove(name);
                continue;
            }
            group.insert("instances", ids);
            if (toggled.contains(name))
                group.insert("hidden", m_collapsedGroups.contains(name));
            groups.insert(name, group);
        }
        for (auto it = updates.begin(); it != updates.end(); ++it) {
            if (it.value().isEmpty())
                continue;
            auto group = groups.value(it.value()).toObject();
            auto ids = group.value("instances").toArray();
            ids.append(it.key());
            group.insert("instances", ids);
            if (!group.contains("hidden"))
                group.insert("hidden", m_collapsedGroups.contains(it.value()));
            groups.insert(it.value(), group);
        }
        if (!groups.isEmpty() || file.contains("groups"))
            file.insert("groups", groups);
        if (root == m_instDir && !m_prismAliases.isEmpty()) {
            auto aliases = m_prismAliases.values();
            aliases.sort();
            file.insert("prismAliases", QJsonArray::fromStringList(aliases));
        }
        if (toggled.contains(QString()) && (root == m_instDir || file.contains("ungrouped"))) {
            auto ungrouped = file.value("ungrouped").toObject();
            ungrouped.insert("hidden", m_collapsedGroups.contains(QString()));
            file.insert("ungrouped", ungrouped);
        }
        if (file == m_groupFiles.value(root))
            continue;
        if (!file.contains("formatVersion"))
            file.insert("formatVersion", QStringLiteral("1"));
        file.insert("groups", groups);
        const auto path = QDir(root).filePath("instgroups.json");
        try {
            const auto previous = m_groupFiles.value(root);
            if (QFileInfo(path).isSymLink() || QFileInfo::exists(path) == previous.isEmpty() ||
                (!previous.isEmpty() && QJsonDocument::fromJson(FS::read(path)).object() != previous)) {
                failed = true;
                qWarning() << "Refusing to replace modified instance group file" << path;
                continue;
            }
            FS::write(path, QJsonDocument(file).toJson());
            m_groupFiles.insert(root, file);
        } catch (const FS::FileSystemException& e) {
            failed = true;
            qWarning() << "Cannot save instance groups" << path << e.cause();
        }
    }
    if (failed) {
        loadGroupList();
        indexGroups();
        return;
    }
    m_savedGroups = m_instanceGroupIndex;
    m_savedCollapsed = m_collapsedGroups;
}

void InstanceList::on_InstFolderChanged(const Setting& setting, QVariant value)
{
    const QString requestedPath = value.toString();
    if (!QDir::current().exists(requestedPath) && !QDir::current().mkpath(requestedPath)) {
        qWarning() << "Could not create new instance folder" << requestedPath;
        m_globalSettings->set(setting.id(), m_instDir);
        return;
    }

    QString newInstDir = QDir(requestedPath).canonicalPath();
    if (newInstDir.isEmpty()) {
        qWarning() << "Could not resolve new instance folder" << requestedPath;
        m_globalSettings->set(setting.id(), m_instDir);
        return;
    }

    if (newInstDir != m_instDir) {
        if (m_groupsLoaded) {
            saveGroupList();
        }

        if (m_watcher) {
            m_watcher->removePath(m_instDir);
        }
        m_instDir = newInstDir;
        if (!m_instDirs.isEmpty())
            m_instDirs[0] = newInstDir;
        if (m_watcher && !m_watcher->addPath(m_instDir)) {
            qWarning() << "Could not watch new instance folder" << m_instDir;
        }

        beginResetModel();
        for (const auto& instance : m_instances) {
            instance->invalidate();
        }
        m_instances.clear();
        m_groupNameCache.clear();
        m_collapsedGroups.clear();
        m_instanceGroupIndex.clear();
        instanceSet.clear();
        m_prismAliases.clear();
        m_groupsLoaded = false;
        m_instancesProbed = false;
        endResetModel();
        emit instancesChanged();
    }
}

void InstanceList::on_GroupStateChanged(const QString& group, bool collapsed)
{
    qDebug() << "Group" << group << (collapsed ? "collapsed" : "expanded");
    if (collapsed) {
        m_collapsedGroups.insert(group);
    } else {
        m_collapsedGroups.remove(group);
    }
    saveGroupList();
}

namespace {
// Unlike FS::copy in this branch, preserve empty directories and links on
// Windows too. Never descend through a link supplied by an imported pack.
bool copyTemplateTree(const QDir& source, const QFileInfo& destination)
{
    if (!source.isReadable() || destination.isSymLink() || destination.isJunction() || !QDir().mkpath(destination.filePath()))
        return false;

    bool complete = true;
    const QDir target(destination.filePath());
    const auto entries = source.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const auto& entry : entries) {
        const QFileInfo output(target, entry.fileName());
        if (output.isSymLink() || output.isJunction() || entry.isJunction()) {
            complete = false;
            continue;
        }
        namespace fs = std::filesystem;
        std::error_code error;
        if (entry.isSymbolicLink()) {
            fs::copy_symlink(entry.filesystemFilePath(), output.filesystemFilePath(), error);
        } else if (entry.isDir()) {
            complete &= copyTemplateTree(QDir(entry.filePath()), output);
        } else if (entry.isFile()) {
            // An existing hard link can alias a file outside this instance.
            if (output.exists() && (!output.isFile() || fs::hard_link_count(output.filesystemFilePath(), error) != 1 || error)) {
                complete = false;
                continue;
            }
            fs::copy_file(entry.filesystemFilePath(), output.filesystemFilePath(), fs::copy_options::overwrite_existing, error);
        } else {
            complete = false;
        }
        if (error) {
            qWarning() << "Failed to copy template entry" << entry.filePath() << QString::fromStdString(error.message());
            complete = false;
        }
    }
    return complete;
}
}  // namespace

bool InstanceList::copyInstanceTemplate(const QString& templateDir, const QString& stagingPath)
{
    const QDir source(templateDir);
    const QDir staging(stagingPath);
    if (templateDir.isEmpty() || stagingPath.isEmpty() || !source.exists() || !staging.exists())
        return false;
    // A template containing the store would recursively copy its own output.
    const auto relative = QDir(source.canonicalPath()).relativeFilePath(staging.canonicalPath());
    if (!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"))
        return false;
    const QFileInfo game(staging, "minecraft");
    const QFileInfo hiddenGame(staging, ".minecraft");
    return copyTemplateTree(source, hiddenGame.exists() && !game.exists() ? hiddenGame : game);
}

class InstanceStaging : public Task {
    Q_OBJECT
    const unsigned minBackoff = 1;
    const unsigned maxBackoff = 16;

   public:
    InstanceStaging(InstanceList* parent, InstanceTask* child, SettingsObject* settings, QString instanceDirectory = {})
        : m_parent(parent), m_instanceDirectory(std::move(instanceDirectory)), backoff(minBackoff, maxBackoff)
    {
        m_stagingPath = m_instanceDirectory.isEmpty() ? parent->getStagedInstancePath() : parent->getStagedInstancePath(m_instanceDirectory);

        m_child.reset(child);

        m_child->setStagingPath(m_stagingPath);
        m_child->setParentSettings(settings);

        connect(child, &Task::succeeded, this, &InstanceStaging::childSucceeded);
        connect(child, &Task::failed, this, &InstanceStaging::childFailed);
        connect(child, &Task::aborted, this, &InstanceStaging::childAborted);
        connect(child, &Task::abortStatusChanged, this, &InstanceStaging::setAbortable);
        connect(child, &Task::abortButtonTextChanged, this, &InstanceStaging::setAbortButtonText);
        connect(child, &Task::status, this, &InstanceStaging::setStatus);
        connect(child, &Task::details, this, &InstanceStaging::setDetails);
        connect(child, &Task::progress, this, &InstanceStaging::setProgress);
        // Preserve the byte-per-second rate at the API-visible wrapper. The
        // staging task is what LauncherApi tracks for instance imports;
        // without this forwarding, the underlying download can be active
        // while task.status incorrectly reports 0 B/s.
        connect(child, &Task::transferRate, this, &InstanceStaging::setTransferRate);
        connect(child, &Task::stepProgress, this, &InstanceStaging::propagateStepProgress);
        connect(child, &Task::warningLogged, this, &Task::warningLogged);
        m_backoffTimer.setSingleShot(true);
        connect(&m_backoffTimer, &QTimer::timeout, this, &InstanceStaging::commitWithRetry);
    }

    ~InstanceStaging() override = default;

    QList<Task*> getSubTasks() const override
    {
        return m_child ? QList<Task*>{ m_child.get() } : QList<Task*>{};
    }

    bool abort() override
    {
        if (!canAbort()) {
            return false;
        }

        if (m_backoffTimer.isActive()) {
            childAborted();
            return true;
        }
        return m_child->abort();
    }
    bool canAbort() const override
    {
        return m_child && ((m_child->isRunning() && m_child->canAbort()) || (m_backoffTimer.isActive() && !m_child->shouldOverride()));
    }

   protected:
    void executeTask() override
    {
        if (m_stagingPath.isNull()) {
            emitFailed(tr("Could not create staging folder"));
            return;
        }

        // Capture the initiating channel, not whichever request happens to
        // own a nested Qt event loop when the downloads complete.
        m_interaction = activeUserInteraction;
        m_window.clear();
        if (!m_interaction && !APPLICATION->isHeadless())
            m_window = QApplication::activeWindow();
        m_child->start();
    }
    QStringList warnings() const override { return m_child->warnings(); }

   private:
    bool confirmSaveChanges()
    {
        auto channelScope = m_child->installScope();
        if (!m_child->updateTarget())
            return true; // commitStagedInstance rechecks target identity.
        auto& update = *m_child->m_update;
        update.approvedSaves.clear();
        const auto conflicts = InstanceOverlay::saveConflicts(update.root, m_stagingPath, m_child->obsoleteFiles());
        for (const auto& world : conflicts) {
            if (activeUserInteraction != m_interaction)
                break; // Never fall back to a dialog or a different API session.
            auto label = world;
            label.replace(QRegularExpression(QStringLiteral("[\\p{Cc}\\p{Cf}\\p{Zl}\\p{Zp}]")), "?");
            const auto prompt = tr("Update existing save %1 in instance %2? The pack may replace, add or delete files in this save. "
                                   "Keep it unchanged unless you have a backup.").arg(label, m_child->originalInstanceID());
            bool approved = false;
            if (m_interaction) {
                if (activeInteractionCancellation && activeInteractionCancellation())
                    return false;
                const auto choice = m_interaction->select(prompt, QJsonArray{ tr("Keep existing save"), tr("Allow changes to this save") });
                if (activeInteractionCancellation && activeInteractionCancellation())
                    return false;
                approved = choice && *choice == 1;
            } else if (m_window) {
                QMessageBox box(QMessageBox::Warning, tr("Update existing save"), prompt, QMessageBox::Yes | QMessageBox::No, m_window);
                box.setTextFormat(Qt::PlainText);
                box.setDefaultButton(QMessageBox::No);
                approved = box.exec() == QMessageBox::Yes;
            }
            if (approved)
                update.approvedSaves.insert(world);
        }
        return true;
    }

   private slots:
    void childSucceeded()
    {
        setAbortable(false);
        m_child->applyTemplate();
        // Prompt once outside the watcher lock, never during a commit retry.
        if (!confirmSaveChanges()) {
            childAborted();
            return;
        }
        commitWithRetry();
    }
    void commitWithRetry()
    {
        setAbortable(false);
        unsigned sleepTime = backoff();
        const bool committed = m_instanceDirectory.isEmpty()
            ? m_parent->commitStagedInstance(m_stagingPath, *m_child, m_child->group(), *m_child)
            : m_parent->commitStagedInstance(m_stagingPath, *m_child, m_child->group(), *m_child, m_instanceDirectory);
        if (committed) {
            m_backoffTimer.stop();
            if (m_child->shouldOverride() && !m_parent->destroyStagingPath(m_stagingPath))
                qWarning() << "Could not remove committed staging directory" << m_stagingPath;
            emitSucceeded();
            return;
        }
        // we actually failed, retry?
        if (sleepTime == maxBackoff) {
            m_backoffTimer.stop();
            childFailed(tr("Failed to commit instance, even after multiple retries. It is being blocked by something."));
            return;
        }
        qDebug() << "Failed to commit instance" << m_child->name() << "Initiating backoff:" << sleepTime;
        m_backoffTimer.start(sleepTime * 500);
        if (!m_child->shouldOverride()) {
            setAbortButtonText(tr("Cancel"));
            setAbortable(true);
        }
    }
    void childFailed(const QString& reason)
    {
        m_backoffTimer.stop();
        m_parent->destroyStagingPath(m_stagingPath);
        emitFailed(reason);
    }

    void childAborted()
    {
        m_backoffTimer.stop();
        m_parent->destroyStagingPath(m_stagingPath);
        emitAborted();
    }

   private:
    InstanceList* m_parent;
    QString m_instanceDirectory;
    /*
     * WHY: the whole reason why this uses an exponential backoff retry scheme is antivirus on Windows.
     * Basically, it starts messing things up while the launcher is extracting/creating instances
     * and causes that horrible failure that is NTFS to lock files in place because they are open.
     */
    ExponentialSeries backoff;
    QString m_stagingPath;
    UserInteraction* m_interaction = nullptr;
    QPointer<QWidget> m_window;
    std::unique_ptr<InstanceTask> m_child;
    QTimer m_backoffTimer;
};

Task* InstanceList::wrapInstanceTask(InstanceTask* task)
{
    return new InstanceStaging(this, task, m_globalSettings);
}

Task* InstanceList::wrapInstanceTask(InstanceTask* task, const QString& instanceDirectory)
{
    const auto normalized = QDir(instanceDirectory).absolutePath();
    return new InstanceStaging(this, task, m_globalSettings, normalized);
}

QString InstanceList::getStagedInstancePath()
{
    return getStagedInstancePath(m_instDir);
}

QString InstanceList::getStagedInstancePath(const QString& instanceDirectory)
{
    if (instanceDirectory.isEmpty() || !writableRoot(InstanceStoreRegistry::normalizePath(instanceDirectory)))
        return {};
    const QString tempRoot = FS::PathCombine(instanceDirectory, ".tmp");

    QString result;
    int tries = 0;

    do {
        if (++tries > 256)
            return {};

        const QString key = QUuid::createUuid().toString(QUuid::Id128).left(6);
        result = FS::PathCombine(tempRoot, key);
    } while (QFileInfo::exists(result));

    if (!QDir::current().mkpath(result))
        return {};
#ifdef Q_OS_WIN32
    SetFileAttributesA(tempRoot.toStdString().c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
#endif
    return result;
}

bool InstanceList::commitStagedInstance(const QString& path,
                                        const InstanceName& instanceName,
                                        QString groupName,
                                        InstanceTask& committing)
{
    if (groupName.isEmpty() && !groupName.isNull())
        groupName = QString();

    return commitStagedInstance(path, instanceName, std::move(groupName), committing, m_instDir);
}

bool InstanceList::commitStagedInstance(const QString& path,
                                        const InstanceName& instanceName,
                                        QString groupName,
                                        InstanceTask& committing,
                                        const QString& instanceDirectory)
{
    if (instanceDirectory.isEmpty())
        return false;
    const bool should_override = committing.shouldOverride();
    QString targetRoot = QDir(instanceDirectory).canonicalPath();
    QString instID;
    QString destination;

    if (should_override) {
        instID = committing.originalInstanceID();
        auto* original = getInstanceById(instID);
        if (!original || original != committing.updateTarget() || original->isRunning() || m_vanillaDescriptors.contains(instID))
            return false;
        const QFileInfo instance(original->instanceRoot());
        destination = instance.canonicalFilePath();
        targetRoot = instance.canonicalPath();
        if (const auto* registry = APPLICATION->instanceStores()) {
            for (const auto& store : registry->stores()) {
                if (QDir(store.path).canonicalPath() == targetRoot && (!store.isPrism() || !store.enabled || !store.writable))
                    return false;
            }
        }
        if (destination.isEmpty() || !m_instDirs.contains(targetRoot) || m_instanceRoots.value(instID) != targetRoot ||
            !QFileInfo(QDir(destination).filePath("instance.cfg")).isFile() || instance.isSymLink() || instance.isJunction())
            return false;
    } else {
        if (!writableRoot(targetRoot) || !m_instDirs.contains(targetRoot))
            return false;
        const auto base = FS::RemoveInvalidFilenameChars(instanceName.modifiedName(), '-');
        for (int suffix = 0; suffix <= 9000; ++suffix) {
            const auto candidate = suffix ? QStringLiteral("%1(%2)").arg(base).arg(suffix) : base;
            const QFileInfo file(QDir(targetRoot), candidate);
            if (candidate.isEmpty() || instanceSet.contains(candidate) || file.exists() || file.isSymLink())
                continue;
            instID = candidate;
            destination = file.absoluteFilePath();
            break;
        }
        if (instID.isEmpty())
            return false;
    }

    {
        std::unique_ptr<WatchLock> lock;
        if (targetRoot == m_instDir)
            lock = std::make_unique<WatchLock>(m_watcher, m_instDir);

        if (should_override) {
            if (!InstanceOverlay::apply(destination, path, committing.obsoleteFiles(), committing.m_update->approvedSaves)) {
                qWarning() << "Failed to override" << path << "to" << destination;
                return false;
            }
            committing.publishUpdate();
        } else {
            if (!FS::move(path, destination)) {
                qWarning() << "Failed to move" << path << "to" << destination;
                return false;
            }

            m_instanceGroupIndex[instID] = groupName;
            increaseGroupCount(groupName);
        }

        committing.m_committedInstanceId = instID;
        instanceSet.insert(instID);
        m_instanceRoots.insert(instID, targetRoot);
        saveGroupList();

        emit instancesChanged();
        emit instanceSelectRequest(instID);
    }

    if (targetRoot != m_instDir) {
        // A destination selected in the creation dialog may not be one of
        // the watched roots yet. Reload the model immediately so the newly
        // committed instance becomes visible without waiting for a watcher.
        m_dirty = true;
        loadList();
    }
    return true;
}

bool InstanceList::destroyStagingPath(const QString& keyPath)
{
    return FS::deletePath(keyPath);
}

int InstanceList::getTotalPlayTime()
{
    updateTotalPlayTime();
    return totalPlayTime;
}

#include "InstanceList.moc"
