/* Copyright 2015-2021 MultiMC Contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <QAbstractListModel>
#include <QDir>
#include <QList>
#include <QPointer>
#include <memory>
#include <expected>
#include <QMimeData>
#include <QString>
#include "BaseInstance.h"
#include "minecraft/World.h"

class QFileSystemWatcher;
class Task;
namespace ClassicInstanceAccess { class ModalWrite; }

class WorldList : public QAbstractListModel {
    Q_OBJECT
   public:
    enum Columns { NameColumn, GameModeColumn, LastPlayedColumn, SizeColumn, InfoColumn };

    enum Roles { ObjectRole = Qt::UserRole + 1, FolderRole, SeedRole, NameRole, GameModeRole, LastPlayedRole, SizeRole, IconFileRole };

    WorldList(const QString& dir, BaseInstance* instance);

    virtual QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const;

    virtual int rowCount(const QModelIndex& parent = QModelIndex()) const { return parent.isValid() ? 0 : static_cast<int>(size()); };
    virtual QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const;
    virtual int columnCount(const QModelIndex& parent) const;

    size_t size() const { return m_worlds.size(); };
    bool empty() const { return size() == 0; }
    World& operator[](size_t index) { return m_worlds[index]; }

    // Synchronous settings and shortcut callers need a populated snapshot before returning.
    virtual bool update();
    static QList<World> scanWorlds(QDir dir);
    enum class LookupError { NotFound, Ambiguous };
    static std::expected<World, LookupError> findWorld(const QString& root, const QString& reference, bool exactFolderOnly = false);
    void refreshAsync();
    QString instanceId() const { return m_instance ? m_instance->id() : QString(); }
    std::shared_ptr<ClassicInstanceAccess::ModalWrite> acquireWrite();
    void installWorld(const QFileInfo& filename);
    std::unique_ptr<Task> createInstallWorldTask(const QFileInfo& filename);
    std::unique_ptr<Task> createCopyWorldTask(int row, const QString& name);
    std::unique_ptr<Task> createRenameWorldTask(int row, const QString& name);
    std::unique_ptr<Task> createDeleteWorldTask(int row);

    /// Removes the world icon, if any
    virtual bool resetIcon(int index);

    /// flags, mostly to support drag&drop
    virtual Qt::ItemFlags flags(const QModelIndex& index) const;
    /// get data for drag action
    virtual QMimeData* mimeData(const QModelIndexList& indexes) const;
    /// get the supported mime types
    virtual QStringList mimeTypes() const;
    /// process data from drop action
    virtual bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent);
    /// what drag actions do we support?
    virtual Qt::DropActions supportedDragActions() const;

    /// what drop actions do we support?
    virtual Qt::DropActions supportedDropActions() const;

    void startWatching();
    void stopWatching();

    virtual bool isValid();

    QDir dir() const { return m_dir; }

    QString instDirPath() const;

    const QList<World>& allWorlds() const { return m_worlds; }

   private slots:
    void directoryChanged(QString path);
    void loadWorldsAsync();

   signals:
    void changed();
    void operationFailed(const QString& reason);

   private:
    std::weak_ptr<ClassicInstanceAccess::ModalWrite> m_access;
    void applySnapshot(QList<World> worlds);
    quint64 m_revision = 0;
    bool m_scanning = false;

   protected:
    QPointer<BaseInstance> m_instance;
    QFileSystemWatcher* m_watcher;
    bool m_isWatching;
    QDir m_dir;
    QList<World> m_worlds;
};
