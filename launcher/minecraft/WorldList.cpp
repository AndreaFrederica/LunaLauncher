// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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

#include "WorldList.h"
#include "WorldTasks.h"
#include "api/InstanceCollaboration.h"
#include "tasks/ConcurrentTask.h"
#include "ui/ClassicInstanceAccess.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <FileSystem.h>
#include <QDebug>
#include <QDirIterator>
#include <QFileSystemWatcher>
#include <QMimeData>
#include <QString>
#include <QThreadPool>
#include <QPointer>
#include <QUrl>
#include <QUuid>
#include <Qt>

WorldList::WorldList(const QString& dir, BaseInstance* instance) : QAbstractListModel(), m_instance(instance), m_dir(dir)
{
    FS::ensureFolderPathExists(m_dir.absolutePath());
    m_dir.setFilter(QDir::Readable | QDir::NoDotAndDotDot | QDir::Files | QDir::Dirs);
    m_dir.setSorting(QDir::Name | QDir::IgnoreCase | QDir::LocaleAware);
    m_watcher = new QFileSystemWatcher(this);
    m_isWatching = false;
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, &WorldList::directoryChanged);
}

void WorldList::startWatching()
{
    if (m_isWatching) {
        return;
    }
    refreshAsync();
    m_isWatching = m_watcher->addPath(m_dir.absolutePath());
    if (m_isWatching) {
        qDebug() << "Started watching" << m_dir.absolutePath();
    } else {
        qDebug() << "Failed to start watching" << m_dir.absolutePath();
    }
}

void WorldList::stopWatching()
{
    if (!m_isWatching) {
        return;
    }
    m_isWatching = !m_watcher->removePath(m_dir.absolutePath());
    if (!m_isWatching) {
        qDebug() << "Stopped watching" << m_dir.absolutePath();
    } else {
        qDebug() << "Failed to stop watching" << m_dir.absolutePath();
    }
}

QList<World> WorldList::scanWorlds(QDir dir)
{
    QList<World> worlds;
    dir.refresh();
    const auto entries = dir.entryInfoList(QDir::Dirs | QDir::Readable | QDir::NoDotAndDotDot,
                                           QDir::Name | QDir::IgnoreCase | QDir::LocaleAware);
    for (const auto& entry : entries) {
        if (!entry.isDir())
            continue;
        World world(entry);
        if (world.isValid())
            worlds.append(std::move(world));
    }
    return worlds;
}

std::expected<World, WorldList::LookupError> WorldList::findWorld(const QString& root, const QString& reference, bool exactFolderOnly)
{
    if (root.isEmpty() || reference.isEmpty())
        return std::unexpected(LookupError::NotFound);
    const auto worlds = scanWorlds(QDir(root));
    // Folder identity wins even if an earlier row has the same display name.
    for (const auto& world : worlds) {
        if (world.folderName() == reference)
            return world;
    }
    if (exactFolderOnly)
        return std::unexpected(LookupError::NotFound);

    const World* candidate = nullptr;
    for (const auto& world : worlds) {
        if (world.folderName().compare(reference, Qt::CaseInsensitive) != 0 && world.name().compare(reference, Qt::CaseInsensitive) != 0)
            continue;
        // Count worlds, not fields: one row can match both folder and display name.
        if (candidate)
            return std::unexpected(LookupError::Ambiguous);
        candidate = &world;
    }
    if (!candidate)
        return std::unexpected(LookupError::NotFound);
    return *candidate;
}

void WorldList::applySnapshot(QList<World> worlds)
{
    beginResetModel();
    m_worlds.swap(worlds);
    endResetModel();
    loadWorldsAsync();
}

bool WorldList::update()
{
    ++m_revision;
    if (!isValid())
        return false;
    applySnapshot(scanWorlds(m_dir));
    return true;
}

void WorldList::refreshAsync()
{
    const auto revision = ++m_revision;
    if (m_scanning)
        return;
    m_scanning = true;
    auto* watcher = new QFutureWatcher<QList<World>>(this);
    connect(watcher, &QFutureWatcher<QList<World>>::finished, this, [this, watcher, revision] {
        watcher->deleteLater();
        m_scanning = false;
        if (revision != m_revision) {
            refreshAsync();
            return;
        }
        applySnapshot(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(scanWorlds, m_dir));
}

void WorldList::directoryChanged(QString)
{
    refreshAsync();
}

bool WorldList::isValid()
{
    return m_dir.exists() && m_dir.isReadable();
}

QString WorldList::instDirPath() const
{
    return m_instance ? QFileInfo(m_instance->instanceRoot()).absoluteFilePath() : QString();
}

std::shared_ptr<ClassicInstanceAccess::ModalWrite> WorldList::acquireWrite()
{
    if (!m_instance || ClassicInstanceAccess::locked(m_instance->id()))
        return {};
    if (auto active = m_access.lock())
        return active;
    auto access = std::make_shared<ClassicInstanceAccess::ModalWrite>(m_instance->id());
    if (!*access)
        return {};
    m_access = access;
    return access;
}

std::unique_ptr<Task> WorldList::createInstallWorldTask(const QFileInfo& filename)
{
    return std::make_unique<InstallWorldTask>(this, filename);
}

std::unique_ptr<Task> WorldList::createCopyWorldTask(int row, const QString& name)
{
    if (row < 0 || row >= m_worlds.size() || name.trimmed().isEmpty())
        return {};
    return std::make_unique<CopyWorldTask>(this, m_worlds.at(row).container(), name);
}

std::unique_ptr<Task> WorldList::createRenameWorldTask(int row, const QString& name)
{
    if (row < 0 || row >= m_worlds.size() || name.trimmed().isEmpty())
        return {};
    return std::make_unique<RenameWorldTask>(this, m_worlds.at(row).container(), name);
}

std::unique_ptr<Task> WorldList::createDeleteWorldTask(int row)
{
    if (row < 0 || row >= m_worlds.size())
        return {};
    return std::make_unique<DeleteWorldTask>(this, m_worlds.at(row).container());
}

bool WorldList::resetIcon(int row)
{
    if (row >= m_worlds.size() || row < 0)
        return false;
    const auto access = acquireWrite();
    if (!access)
        return false;
    const auto id = instanceId();
    if (m_worlds[row].resetIcon()) {
        emit dataChanged(index(row), index(row), { Qt::DecorationRole, WorldList::IconFileRole });
        InstanceCollaboration::instance().notify(id, { "worlds" });
        emit changed();
        return true;
    }
    return false;
}

int WorldList::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : 5;
}

QVariant WorldList::data(const QModelIndex& index, int role) const
{
    if (!index.isValid())
        return QVariant();

    int row = index.row();
    int column = index.column();

    if (row < 0 || row >= m_worlds.size())
        return QVariant();

    QLocale locale;

    auto& world = m_worlds[row];
    switch (role) {
        case Qt::DisplayRole:
            switch (column) {
                case NameColumn:
                    return world.name();

                case GameModeColumn:
                    return world.gameType().toTranslatedString();

                case LastPlayedColumn:
                    return world.lastPlayed();

                case SizeColumn:
                    return locale.formattedDataSize(world.bytes());

                case InfoColumn:
                    if (world.isSymLinkUnder(instDirPath())) {
                        return tr("This world is symbolically linked from elsewhere.");
                    }
                    if (world.isMoreThanOneHardLink()) {
                        return tr("\nThis world is hard linked elsewhere.");
                    }
                    return "";
                default:
                    return QVariant();
            }

        case Qt::UserRole:
            if (column == SizeColumn)
                return QVariant::fromValue<qlonglong>(world.bytes());
            return data(index, Qt::DisplayRole);

        case Qt::ToolTipRole: {
            if (column == InfoColumn) {
                if (world.isSymLinkUnder(instDirPath())) {
                    return tr("Warning: This world is symbolically linked from elsewhere. Editing it will also change the original."
                              "\nCanonical Path: %1")
                        .arg(world.canonicalFilePath());
                }
                if (world.isMoreThanOneHardLink()) {
                    return tr("Warning: This world is hard linked elsewhere. Editing it will also change the original.");
                }
            }
            return world.folderName();
        }
        case ObjectRole: {
            return QVariant::fromValue<void*>((void*)&world);
        }
        case FolderRole: {
            return QDir::toNativeSeparators(dir().absoluteFilePath(world.folderName()));
        }
        case SeedRole: {
            return QVariant::fromValue<qlonglong>(world.seed());
        }
        case NameRole: {
            return world.name();
        }
        case LastPlayedRole: {
            return world.lastPlayed();
        }
        case SizeRole: {
            return QVariant::fromValue<qlonglong>(world.bytes());
        }
        case IconFileRole: {
            return world.iconFile();
        }
        default:
            return QVariant();
    }
}

QVariant WorldList::headerData(int section, [[maybe_unused]] Qt::Orientation orientation, int role) const
{
    switch (role) {
        case Qt::DisplayRole:
            switch (section) {
                case NameColumn:
                    return tr("Name");
                case GameModeColumn:
                    return tr("Game Mode");
                case LastPlayedColumn:
                    return tr("Last Played");
                case SizeColumn:
                    //: World size on disk
                    return tr("Size");
                case InfoColumn:
                    //: special warnings?
                    return tr("Info");
                default:
                    return QVariant();
            }

        case Qt::ToolTipRole:
            switch (section) {
                case NameColumn:
                    return tr("The name of the world.");
                case GameModeColumn:
                    return tr("Game mode of the world.");
                case LastPlayedColumn:
                    return tr("Date and time the world was last played.");
                case SizeColumn:
                    return tr("Size of the world on disk.");
                case InfoColumn:
                    return tr("Information and warnings about the world.");
                default:
                    return QVariant();
            }
        default:
            return QVariant();
    }
}

QStringList WorldList::mimeTypes() const
{
    QStringList types;
    types << "text/uri-list";
    return types;
}

QMimeData* WorldList::mimeData(const QModelIndexList& indexes) const
{
    QList<QUrl> urls;

    for (auto idx : indexes) {
        if (idx.column() != 0)
            continue;

        int row = idx.row();
        if (row < 0 || row >= this->m_worlds.size())
            continue;

        const World& world = m_worlds[row];

        if (!world.isValid() || !world.isOnFS())
            continue;

        QString worldPath = world.container().absoluteFilePath();
        qDebug() << worldPath;
        urls.append(QUrl::fromLocalFile(worldPath));
    }

    auto result = new QMimeData();
    result->setUrls(urls);
    return result;
}

Qt::ItemFlags WorldList::flags(const QModelIndex& index) const
{
    Qt::ItemFlags defaultFlags = QAbstractListModel::flags(index);
    if (index.isValid())
        return Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | defaultFlags;
    else
        return Qt::ItemIsDropEnabled | defaultFlags;
}

Qt::DropActions WorldList::supportedDragActions() const
{
    return Qt::CopyAction;
}

Qt::DropActions WorldList::supportedDropActions() const
{
    return Qt::CopyAction;
}

void WorldList::installWorld(const QFileInfo& filename)
{
    auto* task = createInstallWorldTask(filename).release();
    connect(task, &Task::finished, task, &QObject::deleteLater);
    connect(task, &Task::failed, this, &WorldList::operationFailed);
    task->start();
}

bool WorldList::dropMimeData(const QMimeData* data,
                             Qt::DropAction action,
                             [[maybe_unused]] int row,
                             [[maybe_unused]] int column,
                             [[maybe_unused]] const QModelIndex& parent)
{
    if (action == Qt::IgnoreAction)
        return true;
    // check if the action is supported
    if (!data || !(action & supportedDropActions()))
        return false;
    if (!data->hasUrls() || !m_instance || m_instance->isRunning())
        return false;
    auto batch = std::make_unique<ConcurrentTask>(tr("Importing worlds"), 3);
    const auto urls = data->urls();
    for (const auto& url : urls) {
        if (!url.isLocalFile())
            continue;
        const QFileInfo file(url.toLocalFile());
        if (file.absoluteDir().canonicalPath() != m_dir.canonicalPath())
            batch->addTask(Task::Ptr(createInstallWorldTask(file).release()));
    }
    if (batch->getSubTasks().isEmpty())
        return false;
    const auto access = acquireWrite();
    if (!access)
        return false;
    auto* task = batch.release();
    connect(task, &Task::finished, task, [lease = access]() mutable { lease.reset(); });
    connect(task, &Task::finished, task, &QObject::deleteLater);
    connect(task, &Task::failed, this, &WorldList::operationFailed);
    task->start();
    return true;
}

int64_t calculateWorldSize(const QFileInfo& file)
{
    if (file.isFile() && file.suffix() == "zip") {
        return file.size();
    } else if (file.isDir()) {
        QDirIterator it(file.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
        int64_t total = 0;
        while (it.hasNext()) {
            it.next();
            total += it.fileInfo().size();
        }
        return total;
    }
    return -1;
}

void WorldList::loadWorldsAsync()
{
    const auto revision = m_revision;
    for (int row = 0; row < m_worlds.size(); ++row) {
        const auto file = m_worlds.at(row).container();
        auto* watcher = new QFutureWatcher<int64_t>(this);
        connect(watcher, &QFutureWatcher<int64_t>::finished, this, [this, watcher, revision, row, file] {
            watcher->deleteLater();
            if (revision != m_revision || row >= m_worlds.size() || m_worlds.at(row).container() != file)
                return;
            m_worlds[row].setSize(watcher->result());
            const auto cell = index(row, SizeColumn);
            emit dataChanged(cell, cell, { Qt::DisplayRole, Qt::UserRole, SizeRole });
        });
        watcher->setFuture(QtConcurrent::run(calculateWorldSize, file));
    }
}
