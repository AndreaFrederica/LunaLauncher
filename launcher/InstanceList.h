// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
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

#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QJsonObject>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QStack>
#include <QMap>
#include <QStringList>

#include "BaseInstance.h"
#include "VanillaCompatibleProvider.h"

class QFileSystemWatcher;
class InstanceTask;
struct InstanceName;

using InstanceId = QString;
using GroupId = QString;
using InstanceLocator = std::pair<BaseInstance*, int>;

enum class InstCreateError { NoCreateError = 0, NoSuchVersion, UnknownCreateError, InstExists, CantCreateDir };

enum class GroupsState { NotLoaded, Steady, Dirty };

struct TrashShortcutItem {
    ShortcutData data;
    QString trashPath;
};

struct TrashHistoryItem {
    QString id;
    QString path;
    QString trashPath;
    QString groupName;
    QList<TrashShortcutItem> shortcuts;
};

class InstanceList : public QAbstractListModel {
    Q_OBJECT

   public:
    explicit InstanceList(SettingsObject* settings, const QString& instDir, QObject* parent = 0);
    explicit InstanceList(SettingsObject* settings, const QStringList& instDirs, QObject* parent = 0);
    void setVanillaStores(const QList<QPair<QString, QString>>& stores);
    void setPrismStores(const QStringList& stores);
    virtual ~InstanceList();

   public:
    QModelIndex index(int row, int column = 0, const QModelIndex& parent = QModelIndex()) const override;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    bool setData(const QModelIndex& index, const QVariant& value, int role) override;

    enum AdditionalRoles {
        GroupRole = Qt::UserRole,
        InstancePointerRole = 0x34B1CB48,  ///< Return pointer to real instance
        InstanceIDRole = 0x34B1CB49        ///< Return id if the instance
    };
    /*!
     * \brief Error codes returned by functions in the InstanceList class.
     * NoError Indicates that no error occurred.
     * UnknownError indicates that an unspecified error occurred.
     */
    enum InstListError { NoError = 0, UnknownError };

    BaseInstance* at(int i) const { return m_instances.at(i).get(); }

    // Observers only need the signal source. Calling BaseInstance::settings()
    // would also register every game-specific option for every list row.
    const SettingsObject* settingsSignalsAt(int i) const;

    int count() const { return static_cast<int>(m_instances.size()); }

    InstListError loadList();
    void saveNow();

    /* O(n) */
    BaseInstance* getInstanceById(QString id) const;
    // Reserve the prefix even for malformed or missing UUIDs: never resolve them as names or IDs.
    static bool hasUuidPrefix(const QString& reference) { return reference.startsWith(QStringLiteral("uuid:"), Qt::CaseInsensitive); }
    // Bare references retain exact legacy ID priority. Internal storage remains keyed by id().
    BaseInstance* getInstanceByIdOrUuid(const QString& reference) const;
    /* O(n) */
    BaseInstance* getInstanceByManagedName(const QString& managed_name) const;
    QModelIndex getInstanceIndexById(const QString& id) const;
    QStringList getGroups();
    bool isGroupCollapsed(const QString& groupName);

    GroupId getInstanceGroup(const InstanceId& id) const;
    void setInstanceGroup(const InstanceId& id, GroupId name);

    void deleteGroup(const GroupId& name);
    void renameGroup(const GroupId& src, const GroupId& dst);
    bool trashInstance(const InstanceId& id);
    bool trashedSomething() const;
    bool undoTrashInstance();
    void deleteInstance(const InstanceId& id);

    // Merge into the staged game root before commit or vanilla export.
    static bool copyInstanceTemplate(const QString& templateDir, const QString& stagingPath);

    Task* wrapInstanceTask(InstanceTask* task);
    /** Wrap a creation/import task and commit it into a specific Prism Store. */
    Task* wrapInstanceTask(InstanceTask* task, const QString& instanceDirectory);

    /**
     * Create a new empty staging area for instance creation and @return a path/key top commit it later.
     * Used by instance manipulation tasks.
     */
    QString getStagedInstancePath();
    QString getStagedInstancePath(const QString& instanceDirectory);

    /**
     * Commit the staging area given by @keyPath to the provider - used when creation succeeds.
     * Used by instance manipulation tasks.
     * should_override is used when another similar instance already exists, and we want to override it
     * - for instance, when updating it.
     */
    bool commitStagedInstance(const QString& keyPath, const InstanceName& instanceName, QString groupName, InstanceTask&);
    bool commitStagedInstance(const QString& keyPath, const InstanceName& instanceName, QString groupName, InstanceTask&, const QString& instanceDirectory);

    /**
     * Destroy a previously created staging area given by @keyPath - used when creation fails.
     * Used by instance manipulation tasks.
     */
    bool destroyStagingPath(const QString& keyPath);

    int getTotalPlayTime();

    Qt::DropActions supportedDragActions() const override;

    Qt::DropActions supportedDropActions() const override;

    bool canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) const override;

    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) override;

    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;

    QStringList getLinkedInstancesById(const QString& id) const;

    /** All enabled instance roots currently watched by this model. */
    bool isInstanceWritable(const QString& id) const;
    QStringList instanceDirectories() const { return m_instDirs; }

   signals:
    void dataIsInvalid();
    void instancesChanged();
    void instanceRemovalStarting(BaseInstance* instance);
    void instanceRemovalFailed(BaseInstance* instance);
    void instanceSelectRequest(QString instanceId);
    void groupsChanged(QSet<QString> groups);

   public slots:
    void on_InstFolderChanged(const Setting& setting, QVariant value);
    void on_GroupStateChanged(const QString& group, bool collapsed);

   private slots:
    void propertiesChanged(BaseInstance* inst);
    void providerUpdated();

   private:
    int getInstIndex(BaseInstance* inst) const;
    void updateTotalPlayTime();
    void suspendWatch();
    void resumeWatch();
    void add(std::vector<std::unique_ptr<BaseInstance>>& list);
    bool writableRoot(const QString& root) const;
    bool removeInstanceFiles(BaseInstance* instance, QString* trashPath);
    QString groupRoot(const QString& id) const;
    QString groupMember(const QString& id) const;
    void loadGroupList();
    void indexGroups();
    void saveGroupList();
    QList<InstanceId> discoverInstances();
    std::unique_ptr<BaseInstance> loadInstance(const InstanceId& id, const QString& instanceRoot = QString());

    void increaseGroupCount(const QString& group);
    void decreaseGroupCount(const QString& group);

   private:
    int m_watchLevel = 0;
    int totalPlayTime = 0;
    bool m_dirty = false;
    std::vector<std::unique_ptr<BaseInstance>> m_instances;
    // id -> refs
    QMap<QString, int> m_groupNameCache;

    SettingsObject* m_globalSettings;
    QString m_instDir;
    QStringList m_instDirs;
    QMap<InstanceId, QString> m_instanceRoots;
    QMap<InstanceId, VanillaInstanceDescriptor> m_vanillaDescriptors;
    QMap<InstanceId, QString> m_prismAliasPaths;
    QSet<QString> m_prismAliases;
    QList<QPair<QString, QString>> m_vanillaStores;
    QFileSystemWatcher* m_watcher;
    QFileSystemWatcher* m_configWatcher;
    QMap<QString, QString> m_configOwners;
    QSet<QString> m_pendingConfigs;
    // FIXME: this is so inefficient that looking at it is almost painful.
    QMap<QString, QJsonObject> m_groupFiles;
    QMap<InstanceId, GroupId> m_savedGroups;
    QSet<QString> m_savedCollapsed;
    QSet<QString> m_collapsedGroups;
    QMap<InstanceId, GroupId> m_instanceGroupIndex;
    QMap<InstanceId, GroupId> m_foreignGroupIndex;
    QSet<InstanceId> instanceSet;
    bool m_groupsLoaded = false;
    bool m_instancesProbed = false;

    QStack<TrashHistoryItem> m_trashHistory;
};
