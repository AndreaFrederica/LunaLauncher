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

#include <QDebug>
#include <QDirIterator>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeData>
#include <QSet>
#include <QStack>
#include <QTimer>
#include <QUuid>
#include <filesystem>

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceStore.h"
#include "InstanceOverlay.h"
#include "ExponentialSeries.h"
#include "FileSystem.h"

#include "InstanceTask.h"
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

InstanceList::InstanceList(SettingsObject* settings, const QString& instDir, QObject* parent)
    : InstanceList(settings, QStringList{ instDir }, parent)
{
}

InstanceList::InstanceList(SettingsObject* settings, const QStringList& instDirs, QObject* parent)
    : QAbstractListModel(parent), m_globalSettings(settings)
{
    resumeWatch();

    // Create and normalize every configured root. The first root remains the
    // primary root for staging and the legacy group file.
    for (const auto& instDir : instDirs) {
        if (instDir.trimmed().isEmpty())
            continue;
        if (!QDir::current().exists(instDir))
            QDir::current().mkpath(instDir);
        const auto normalized = QDir(instDir).canonicalPath();
        if (!normalized.isEmpty() && !m_instDirs.contains(normalized))
            m_instDirs.append(normalized);
    }
    if (m_instDirs.isEmpty()) {
        const auto fallback = QDir::current().absoluteFilePath(QStringLiteral("instances"));
        QDir::current().mkpath(fallback);
        m_instDirs.append(QDir(fallback).canonicalPath());
    }

    connect(this, &InstanceList::instancesChanged, this, &InstanceList::providerUpdated);

    m_instDir = m_instDirs.constFirst();
    m_watcher = new QFileSystemWatcher(this);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, &InstanceList::instanceDirContentsChanged);
    for (const auto& root : m_instDirs)
        m_watcher->addPath(root);
}

InstanceList::~InstanceList() {}

void InstanceList::setVanillaStores(const QList<QPair<QString, QString>>& stores)
{
    m_vanillaStores = stores;
    m_dirty = true;
}

void InstanceList::setPrismStores(const QStringList& stores)
{
    QStringList normalized;
    for (const auto& path : stores) {
        if (path.trimmed().isEmpty())
            continue;
        QDir().mkpath(path);
        const auto canonical = QDir(path).canonicalPath();
        if (!canonical.isEmpty() && !normalized.contains(canonical))
            normalized.append(canonical);
    }
    if (normalized.isEmpty() || normalized == m_instDirs)
        return;
    for (const auto& path : m_instDirs)
        m_watcher->removePath(path);
    m_instDirs = normalized;
    m_instDir = m_instDirs.constFirst();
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
    if (!inst) {
        qDebug() << "Attempt to set a null instance's group";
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
        emit dataChanged(index(idx), index(idx), { GroupRole });
        saveGroupList();
    }
}

QStringList InstanceList::getGroups()
{
    return m_groupNameCache.keys();
}

void InstanceList::deleteGroup(const GroupId& name)
{
    m_groupNameCache.remove(name);
    m_collapsedGroups.remove(name);

    bool removed = false;
    qDebug() << "Delete group" << name;
    for (auto& instance : m_instances) {
        const QString& instID = instance->id();
        const QString instGroupName = getInstanceGroup(instID);
        if (instGroupName == name) {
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
    m_groupNameCache.remove(src);
    if (m_collapsedGroups.remove(src))
        m_collapsedGroups.insert(dst);

    bool modified = false;
    qDebug() << "Rename group" << src << "to" << dst;
    for (auto& instance : m_instances) {
        const QString& instID = instance->id();
        const QString instGroupName = getInstanceGroup(instID);
        if (instGroupName == src) {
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

bool InstanceList::trashInstance(const InstanceId& id)
{
    auto inst = getInstanceById(id);
    if (!inst) {
        qWarning() << "Cannot trash instance" << id << ". No such instance is present (deleted externally?).";
        return false;
    }

    QString cachedGroupId = m_instanceGroupIndex[id];

    qDebug() << "Will trash instance" << id;
    QString trashedLoc;

    if (m_instanceGroupIndex.remove(id)) {
        decreaseGroupCount(cachedGroupId);
        saveGroupList();
    }

    if (!FS::trash(inst->instanceRoot(), &trashedLoc)) {
        qWarning() << "Trash of instance" << id << "has not been completely successful...";
        return false;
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

    m_instanceGroupIndex[top.id] = top.groupName;
    increaseGroupCount(top.groupName);

    saveGroupList();
    emit instancesChanged();
    return ok;
}

void InstanceList::deleteInstance(const InstanceId& id)
{
    auto inst = getInstanceById(id);
    if (!inst) {
        qWarning() << "Cannot delete instance" << id << ". No such instance is present (deleted externally?).";
        return;
    }

    QString cachedGroupId = m_instanceGroupIndex[id];

    if (m_instanceGroupIndex.remove(id)) {
        decreaseGroupCount(cachedGroupId);
        saveGroupList();
    }

    qDebug() << "Will delete instance" << id;
    if (!FS::deletePath(inst->instanceRoot())) {
        qWarning() << "Deletion of instance" << id << "has not been completely successful...";
        return;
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
    if (!m_groupsLoaded)
        loadGroupList();
    bool aliasesChanged = false;
    m_prismAliasPaths.clear();
    m_instanceRoots.clear();
    m_instancePaths.clear();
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
            qInfo() << "Found instance ID" << id << "in" << root;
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
            m_instancePaths.insert(descriptor.stableId, descriptor.root);
            if (!descriptor.group.isEmpty())
                m_foreignGroupIndex.insert(descriptor.stableId, descriptor.group);
            instanceSet.insert(descriptor.stableId);
        }
    }
    m_instancesProbed = true;
    if (aliasesChanged)
        saveGroupList();
    return out;
}

InstanceList::InstListError InstanceList::loadList()
{
    auto existingIds = getIdMapping(m_instances);

    std::vector<std::unique_ptr<BaseInstance>> newList;

    for (auto& id : discoverInstances()) {
        if (existingIds.contains(id)) {
            auto* existing = existingIds.value(id).first;
            const auto expectedRoot = m_instancePaths.contains(id)
                ? m_instancePaths.value(id)
                : m_prismAliasPaths.value(id, FS::PathCombine(m_instanceRoots.value(id), id));
            const auto canonicalExisting = QFileInfo(existing->instanceRoot()).canonicalFilePath();
            const auto canonicalExpected = QFileInfo(expectedRoot).canonicalFilePath();
            if (canonicalExisting == canonicalExpected ||
                (canonicalExisting.isEmpty() && QDir::cleanPath(existing->instanceRoot()) == QDir::cleanPath(expectedRoot))) {
                existingIds.remove(id);
                qInfo() << "Should keep and soft-reload" << id;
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
    if (newList.size()) {
        add(newList);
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

void InstanceList::add(std::vector<std::unique_ptr<BaseInstance>>& t)
{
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
    if (!m_groupsLoaded) {
        loadGroupList();
    }

    const auto root = instanceRoot.isEmpty() ? m_instanceRoots.value(id, m_instDir) : instanceRoot;
    auto instancePath = m_instancePaths.value(id, m_prismAliasPaths.value(id, FS::PathCombine(root, id)));
    if (m_instancePaths.contains(id)) {
        for (const auto& [storeId, storeRoot] : m_vanillaStores) {
            for (const auto& descriptor : VanillaCompatibleProvider::scan(storeId, storeRoot)) {
                if (descriptor.stableId != id) continue;
                const auto settingsPath = QDir(instancePath).filePath(QStringLiteral("luna.settings.json"));
                auto settings = std::make_unique<JSONSettingsObject>(settingsPath);
                return std::make_unique<VanillaInstance>(m_globalSettings, std::move(settings), descriptor);
            }
        }
    }
    auto instanceSettings = std::make_unique<INISettingsObject>(FS::PathCombine(instancePath, "instance.cfg"));
    std::unique_ptr<BaseInstance> inst;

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
    qDebug() << "Loaded instance" << inst->name() << "from" << inst->instanceRoot();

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

void InstanceList::saveGroupList()
{
    qDebug() << "Will save group list now.";
    if (!m_instancesProbed) {
        qDebug() << "Group saving prevented because we don't know the full list of instances yet.";
        return;
    }
    WatchLock foo(m_watcher, m_instDir);
    QString groupFileName = m_instDir + "/instgroups.json";
    QMap<QString, QSet<QString>> reverseGroupMap;
    for (auto iter = m_instanceGroupIndex.begin(); iter != m_instanceGroupIndex.end(); iter++) {
        const QString& id = iter.key();
        QString group = iter.value();
        if (group.isEmpty())
            continue;
        if (!instanceSet.contains(id)) {
            qDebug() << "Skipping saving missing instance" << id << "to groups list.";
            continue;
        }

        if (!reverseGroupMap.count(group)) {
            QSet<QString> set;
            set.insert(id);
            reverseGroupMap[group] = set;
        } else {
            QSet<QString>& set = reverseGroupMap[group];
            set.insert(id);
        }
    }
    QJsonObject toplevel;
    toplevel.insert("formatVersion", QJsonValue(QString("1")));
    QJsonObject groupsArr;
    for (auto iter = reverseGroupMap.begin(); iter != reverseGroupMap.end(); iter++) {
        auto list = iter.value();
        auto name = iter.key();
        QJsonObject groupObj;
        QJsonArray instanceArr;
        groupObj.insert("hidden", QJsonValue(m_collapsedGroups.contains(name)));
        for (auto item : list) {
            instanceArr.append(QJsonValue(item));
        }
        groupObj.insert("instances", instanceArr);
        groupsArr.insert(name, groupObj);
    }
    toplevel.insert("groups", groupsArr);
    if (!m_prismAliases.isEmpty()) {
        auto aliases = m_prismAliases.values();
        aliases.sort();
        toplevel.insert("prismAliases", QJsonArray::fromStringList(aliases));
    }
    // empty string represents ungrouped "group"
    if (m_collapsedGroups.contains("")) {
        QJsonObject ungrouped;
        ungrouped.insert("hidden", QJsonValue(true));
        toplevel.insert("ungrouped", ungrouped);
    }
    QJsonDocument doc(toplevel);
    try {
        FS::write(groupFileName, doc.toJson());
        qDebug() << "Group list saved.";
    } catch (const FS::FileSystemException& e) {
        qCritical() << "Failed to write instance group file :" << e.cause();
    }
}

void InstanceList::loadGroupList()
{
    qDebug() << "Will load group list now.";

    QString groupFileName = m_instDir + "/instgroups.json";

    // if there's no group file, fail
    if (!QFileInfo(groupFileName).exists())
        return;

    QByteArray jsonData;
    try {
        jsonData = FS::read(groupFileName);
    } catch (const FS::FileSystemException& e) {
        qCritical() << "Failed to read instance group file :" << e.cause();
        return;
    }

    QJsonParseError error;
    QJsonDocument jsonDoc = QJsonDocument::fromJson(jsonData, &error);

    // if the json was bad, fail
    if (error.error != QJsonParseError::NoError) {
        qCritical() << QString("Failed to parse instance group file: %1 at offset %2")
                           .arg(error.errorString(), QString::number(error.offset))
                           .toUtf8();
        return;
    }

    // if the root of the json wasn't an object, fail
    if (!jsonDoc.isObject()) {
        qWarning() << "Invalid group file. Root entry should be an object.";
        return;
    }

    QJsonObject rootObj = jsonDoc.object();

    // Make sure the format version matches, otherwise fail.
    if (rootObj.value("formatVersion").toVariant().toInt() != GROUP_FILE_FORMAT_VERSION)
        return;

    // Get the groups. if it's not an object, fail
    if (!rootObj.value("groups").isObject()) {
        qWarning() << "Invalid group list JSON: 'groups' should be an object.";
        return;
    }

    m_instanceGroupIndex.clear();
    m_groupNameCache.clear();

    for (const auto& alias : rootObj.value("prismAliases").toArray()) {
        if (alias.isString() && alias.toString().startsWith("prism-"))
            m_prismAliases.insert(alias.toString());
    }
    // Iterate through all the groups.
    QJsonObject groupMapping = rootObj.value("groups").toObject();
    for (QJsonObject::iterator iter = groupMapping.begin(); iter != groupMapping.end(); iter++) {
        QString groupName = iter.key();

        if (iter.key().isEmpty()) {
            qWarning() << "Redundant empty group found";
            continue;
        }

        // If not an object, complain and skip to the next one.
        if (!iter.value().isObject()) {
            qWarning() << QString("Group '%1' in the group list should be an object").arg(groupName).toUtf8();
            continue;
        }

        QJsonObject groupObj = iter.value().toObject();
        if (!groupObj.value("instances").isArray()) {
            qWarning() << QString("Group '%1' in the group list is invalid. It should contain an array called 'instances'.")
                              .arg(groupName)
                              .toUtf8();
            continue;
        }

        auto hidden = groupObj.value("hidden").toBool(false);
        if (hidden)
            m_collapsedGroups.insert(groupName);

        // Iterate through the list of instances in the group.
        QJsonArray instancesArray = groupObj.value("instances").toArray();

        for (auto value : instancesArray) {
            m_instanceGroupIndex[value.toString()] = groupName;
            increaseGroupCount(groupName);
        }
    }

    bool ungroupedHidden = false;
    if (rootObj.value("ungrouped").isObject()) {
        QJsonObject ungrouped = rootObj.value("ungrouped").toObject();
        ungroupedHidden = ungrouped.value("hidden").toBool(false);
    }
    if (ungroupedHidden) {
        // empty string represents ungrouped "group"
        m_collapsedGroups.insert("");
    }
    m_groupsLoaded = true;
    qDebug() << "Group list loaded.";
}

void InstanceList::instanceDirContentsChanged(const QString& path)
{
    Q_UNUSED(path);
    emit instancesChanged();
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
        // staging task is what OperationService tracks for instance imports;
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

        m_child->start();
    }
    QStringList warnings() const override { return m_child->warnings(); }

   private slots:
    void childSucceeded()
    {
        setAbortable(false);
        m_child->applyTemplate();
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
        if (!original || original != committing.updateTarget() || original->isRunning() || m_instancePaths.contains(instID))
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
        if (targetRoot.isEmpty() || !m_instDirs.contains(targetRoot))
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
            if (!InstanceOverlay::apply(destination, path, committing.obsoleteFiles())) {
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
        if (targetRoot != m_instDir)
            m_instanceRoots.insert(instID, targetRoot);

        emit instancesChanged();
        emit instanceSelectRequest(instID);
    }

    if (targetRoot == m_instDir)
        saveGroupList();
    else {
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
