// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include "ModFolderModel.h"

#include <FileSystem.h>
#include <QAbstractButton>
#include <QDebug>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHeaderView>
#include <QIcon>
#include <QMimeData>
#include <QString>
#include <QStyle>
#include <QThreadPool>
#include <QUrl>
#include <QUuid>
#include <algorithm>

#include "minecraft/Component.h"
#include "Application.h"
#include "minecraft/mod/Resource.h"
#include "minecraft/mod/ResourceFolderModel.h"
#include "minecraft/mod/tasks/LocalModParseTask.h"
#include "modplatform/ModIndex.h"
#include "ui/dialogs/CustomMessageBox.h"

ModFolderModel::ModFolderModel(const QString& id, const QDir& dir, BaseInstance* instance, bool is_indexed, bool create_dir, QObject* parent)
    : ResourceFolderModel(dir, instance, is_indexed, create_dir, parent), m_id(id)
{
    m_column_names = QStringList({ "Enable", "Name", "Version", "Last Modified", "Provider", "Size", "Side", "Loaders",
                                   "Minecraft Versions", "Release Type", "Requires", "Required By", "Category", "File Name" });
    m_column_names_translated =
        QStringList({ tr("Enable"), tr("Name"), tr("Version"), tr("Last Modified"), tr("Provider"), tr("Size"), tr("Side"),
                      tr("Loaders"), tr("Minecraft Versions"), tr("Release Type"), tr("Requires"), tr("Required By"), tr("Category"), tr("File Name") });
    m_column_sort_keys = { SortType::ENABLED, SortType::NAME,       SortType::VERSION, SortType::DATE,
                           SortType::PROVIDER,     SortType::SIZE,     SortType::SIDE,       SortType::LOADERS, SortType::MC_VERSIONS,
                           SortType::RELEASE_TYPE, SortType::REQUIRES, SortType::REQUIRED_BY, SortType::CATEGORY, SortType::FILENAME };
    m_column_resize_modes = { QHeaderView::Fixed, QHeaderView::Stretch,     QHeaderView::Interactive,
                              QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive,
                              QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive,
                              QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive };
    m_columnsHideable = { false, false, true, true, true, true, true, true, true, true, true, true, true, true };

    m_categoryStore.load(dir);

    connect(this, &ModFolderModel::parseFinished, this, &ModFolderModel::onParseFinished);
    connect(this, &ModFolderModel::updateFinished, this, &ModFolderModel::onParseFinished);
    connect(this, &ModFolderModel::updateFinished, this, &ModFolderModel::reloadCategories);
}

namespace {
QIcon fallbackIcon(ModPlatform::ModLoaderType type)
{
    switch (type) {
        default:
            return QIcon::fromTheme("loadermods");
        case ModPlatform::ModLoaderType::NeoForge:
            return QIcon::fromTheme("neoforged");
        case ModPlatform::ModLoaderType::Forge:
            return QIcon::fromTheme("forge");
        case ModPlatform::ModLoaderType::LiteLoader:
            return QIcon::fromTheme("liteloader");
        case ModPlatform::ModLoaderType::Fabric:
            return QIcon::fromTheme("fabricmc");
        case ModPlatform::ModLoaderType::Quilt:
            return QIcon::fromTheme("quiltmc");
    }
}
}  // namespace

QVariant ModFolderModel::data(const QModelIndex& index, int role) const
{
    if (!validateIndex(index))
        return {};

    int row = index.row();
    int column = index.column();
    if (role == Qt::DecorationRole)
        return resourceDecoration(index);

    if (column == FileNameColumn && role == Qt::DisplayRole)
        return at(index.row()).fileinfo().fileName();

    switch (role) {
        case Qt::BackgroundRole:
            return rowBackground(row);
        case Qt::DisplayRole:
            switch (column) {
                case VersionColumn: {
                    switch (at(row).type()) {
                        case ResourceType::FOLDER:
                            return tr("Folder");
                        case ResourceType::SINGLEFILE:
                            return tr("File");
                        default:
                            return at(row).version();
                    }
                }
                case SideColumn: {
                    return at(row).side();
                }
                case LoadersColumn: {
                    return at(row).loaders();
                }
                case McVersionsColumn: {
                    return at(row).mcVersions();
                }
                case ReleaseTypeColumn: {
                    return at(row).releaseType();
                }
                case RequiredByColumn: {
                    return at(row).requiredByCount();
                }
                case RequiresColumn: {
                    return at(row).requiresCount();
                }
                case CategoryColumn: {
                    return categoryForResource(at(row));
                }
            }
            break;
        case ThumbnailRole: {
            if (column == NameColumn) {
                const auto image = at(row).icon({ 32, 32 }, Qt::KeepAspectRatio);
                if (!image.isNull())
                    return image;
                // Luna stores loader flags in pack metadata, not in ModDetails.
                const auto metadata = at(row).metadata();
                if (metadata) {
                    const auto loaders = ModPlatform::modLoaderTypesToList(metadata->loaders);
                    if (loaders.size() == 1)
                        return fallbackIcon(loaders.first()).pixmap(32, 32);
                }
                return QIcon::fromTheme("loadermods").pixmap(32, 32);
            }
            break;
        }
        default:
            break;
    }

    // map the columns to the base equivilents
    QModelIndex mappedIndex;
    switch (column) {
        case ActiveColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::ActiveColumn);
            break;
        case NameColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::NameColumn);
            break;
        case DateColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::DateColumn);
            break;
        case ProviderColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::ProviderColumn);
            break;
        case SizeColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::SizeColumn);
            break;
    }

    if (mappedIndex.isValid()) {
        return ResourceFolderModel::data(mappedIndex, role);
    }

    return {};
}

QString ModFolderModel::categoryForResource(const Resource& resource) const
{
    return m_categoryStore.categoryFor(resource.fileinfo().fileName());
}

void ModFolderModel::reloadCategories()
{
    m_categoryStore.load(dir());
    if (rowCount() > 0)
        emit dataChanged(index(0, CategoryColumn), index(rowCount() - 1, CategoryColumn), { Qt::DisplayRole });
}

bool ModFolderModel::setCategoryFor(const QStringList& fileNames, const QString& category)
{
    m_categoryStore.setCategory(fileNames, category);
    const bool ok = m_categoryStore.save(dir());
    if (rowCount() > 0)
        emit dataChanged(index(0, CategoryColumn), index(rowCount() - 1, CategoryColumn), { Qt::DisplayRole });
    return ok;
}

bool ModFolderModel::addCategory(const QString& category)
{
    m_categoryStore.addCategory(category);
    return m_categoryStore.save(dir());
}

bool ModFolderModel::renameCategory(const QString& oldName, const QString& newName)
{
    if (!m_categoryStore.renameCategory(oldName, newName))
        return false;
    const bool ok = m_categoryStore.save(dir());
    if (rowCount() > 0)
        emit dataChanged(index(0, CategoryColumn), index(rowCount() - 1, CategoryColumn), { Qt::DisplayRole });
    return ok;
}

bool ModFolderModel::removeCategory(const QString& category)
{
    if (!m_categoryStore.removeCategory(category))
        return false;
    const bool ok = m_categoryStore.save(dir());
    if (rowCount() > 0)
        emit dataChanged(index(0, CategoryColumn), index(rowCount() - 1, CategoryColumn), { Qt::DisplayRole });
    return ok;
}

QVariant ModFolderModel::headerData(int section, [[maybe_unused]] Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && section == FileNameColumn) {
        if (role == Qt::DisplayRole)
            return columnNames().at(section);
        if (role == Qt::ToolTipRole)
            return tr("The file name of the resource.");
    }
    switch (role) {
        case Qt::DisplayRole:
            switch (section) {
                case ActiveColumn:
                case NameColumn:
                case VersionColumn:
                case DateColumn:
                case ProviderColumn:
                case SideColumn:
                case LoadersColumn:
                case McVersionsColumn:
                case ReleaseTypeColumn:
                case SizeColumn:
                case RequiredByColumn:
                case RequiresColumn:
                    return columnNames().at(section);
                default:
                    return QVariant();
            }

        case Qt::ToolTipRole:
            switch (section) {
                case ActiveColumn:
                    return tr("Is the mod enabled?");
                case NameColumn:
                    return tr("The name of the mod.");
                case VersionColumn:
                    return tr("The version of the mod.");
                case DateColumn:
                    return tr("The date and time this mod was last changed (or added).");
                case ProviderColumn:
                    return tr("The source provider of the mod.");
                case SideColumn:
                    return tr("On what environment the mod is running.");
                case LoadersColumn:
                    return tr("The mod loader.");
                case McVersionsColumn:
                    return tr("The supported minecraft versions.");
                case ReleaseTypeColumn:
                    return tr("The release type.");
                case SizeColumn:
                    return tr("The size of the mod.");
                case RequiredByColumn:
                    return tr("For each mod, the number of other mods which depend on it.");
                case RequiresColumn:
                    return tr("For each mod, the number of other mods it depends on.");
                default:
                    return QVariant();
            }
        default:
            return QVariant();
    }
}

int ModFolderModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : NUM_COLUMNS;
}

Task* ModFolderModel::createParseTask(Resource& resource)
{
    return new LocalModParseTask(m_next_resolution_ticket, resource.type(), resource.fileinfo());
}

bool ModFolderModel::isValid()
{
    return m_dir.exists() && m_dir.isReadable();
}

void ModFolderModel::onParseSucceeded(int ticket, QString mod_id)
{
    auto iter = m_active_parse_tasks.constFind(ticket);
    if (iter == m_active_parse_tasks.constEnd())
        return;

    const int row = m_resources_index.value(mod_id, -1);
    if (row < 0 || row >= m_resources.size())
        return;

    auto parse_task = *iter;
    auto cast_task = static_cast<LocalModParseTask*>(parse_task.get());

    Q_ASSERT(cast_task->token() == ticket);

    auto result = cast_task->result();
    if (result)
        at(row).finishResolvingWithDetails(std::move(result->details));
    emit dataChanged(index(row, 0), index(row, columnCount({}) - 1));
}

int ModFolderModel::currentRow(Mod* mod) const
{
    if (!mod)
        return -1;
    const int row = m_resources_index.value(mod->internal_id(), -1);
    return row >= 0 && row < m_resources.size() && m_resources.at(row).get() == mod ? row : -1;
}

void ModFolderModel::onParseFinished()
{
    if (hasPendingParseTasks()) {
        return;
    }
    const auto mods = allMods();
    QHash<QString, Mod*> byId;
    for (auto* mod : mods) {
        if (!byId.contains(mod->mod_id()))
            byId.insert(mod->mod_id(), mod);
    }

    m_requires.clear();
    m_requiredBy.clear();

    auto addEdge = [this](Mod* source, Mod* target) {
        if (!target || source == target)
            return;
        auto& required = m_requires[source->mod_id()];
        auto& dependents = m_requiredBy[target->mod_id()];
        if (!required.contains(target))
            required.append(target);
        if (!dependents.contains(source))
            dependents.append(source);
    };
    auto findByProjectID = [&mods](QVariant modId, ModPlatform::ResourceProvider provider) -> Mod* {
        auto found = std::find_if(mods.begin(), mods.end(), [modId, provider](Mod* m) {
            return m->metadata() && m->metadata()->provider == provider && m->metadata()->project_id == modId;
        });
        return found != mods.end() ? *found : nullptr;
    };
    for (auto mod : mods) {
        for (const auto& dep : mod->dependencies())
            addEdge(mod, byId.value(dep));
        if (mod->metadata()) {
            for (auto dep : mod->metadata()->dependencies) {
                if (dep.type == ModPlatform::DependencyType::Required) {
                    addEdge(mod, findByProjectID(dep.addonId, mod->metadata()->provider));
                }
            }
        }
    }
    for (auto mod : mods) {
        auto id = mod->mod_id();
        if (mod->requiredByCount() != m_requiredBy[id].count() || mod->requiresCount() != m_requires[id].count()) {
            mod->setRequiredByCount(m_requiredBy[id].count());
            mod->setRequiresCount(m_requires[id].count());
            int row = m_resources_index[mod->internal_id()];
            emit dataChanged(index(row), index(row, columnCount(QModelIndex()) - 1));
        }
    }
}

QSet<Mod*> ModFolderModel::collectMods(const QSet<Mod*>& roots, const Relations& edges, bool enable) const
{
    auto pending = roots.values();
    auto seen = roots;
    QSet<Mod*> affected;
    while (!pending.isEmpty()) {
        const auto it = edges.constFind(pending.takeLast()->mod_id());
        if (it == edges.cend())
            continue;
        for (const auto& ref : it.value()) {
            auto* mod = ref.data();
            if (currentRow(mod) < 0 || seen.contains(mod))
                continue;
            seen.insert(mod);
            pending.append(mod);
            if (mod->enabled() != enable)
                affected.insert(mod);
        }
    }
    return affected;
}

QModelIndexList ModFolderModel::getAffectedMods(const QModelIndexList& indexes, EnableAction action)
{
    if (indexes.isEmpty())
        return {};

    QModelIndexList affectedList = {};
    auto affectedModsList = selectedMods(indexes);
    auto affectedMods = QSet(affectedModsList.begin(), affectedModsList.end());
    switch (action) {
        case EnableAction::ENABLE: {
            affectedMods = collectMods(affectedMods, m_requires, true);
            break;
        }
        case EnableAction::DISABLE: {
            affectedMods = collectMods(affectedMods, m_requiredBy, false);
            break;
        }
        case EnableAction::TOGGLE: {
            return {};  // this function should not be called with TOGGLE
        }
    }
    for (auto affected : affectedMods) {
        if (const int row = currentRow(affected); row >= 0)
            affectedList << index(row, 0);
    }
    return affectedList;
}

bool ModFolderModel::setResourceEnabled(const QModelIndexList& indexes, EnableAction action)
{
    if (indexes.isEmpty())
        return {};

    auto indexedModsList = selectedMods(indexes);
    auto indexedMods = QSet(indexedModsList.begin(), indexedModsList.end());

    QSet<Mod*> toEnable = {};
    QSet<Mod*> toDisable = {};

    switch (action) {
        case EnableAction::ENABLE: {
            toEnable = indexedMods;
            break;
        }
        case EnableAction::DISABLE: {
            toDisable = indexedMods;
            break;
        }
        case EnableAction::TOGGLE: {
            for (auto mod : indexedMods) {
                if (mod->enabled()) {
                    toDisable << mod;
                } else {
                    toEnable << mod;
                }
            }
            break;
        }
    }

    auto requiredToEnable = collectMods(toEnable, m_requires, true) - indexedMods;
    auto requiredToDisable = collectMods(toDisable, m_requiredBy, false) - indexedMods;

    QHash<Mod*, QPointer<Mod>> targets;
    const QPointer<ModFolderModel> guard(this);
    for (auto* mod : indexedMods | requiredToEnable | requiredToDisable)
        targets.insert(mod, mod);
    auto toList = [this, &targets](const QSet<Mod*>& mods) {
        QModelIndexList list;
        for (auto mod : mods) {
            if (const int row = currentRow(targets.value(mod).data()); row >= 0)
                list << index(row, 0);
        }
        return list;
    };

    if (requiredToEnable.size() > 0 || requiredToDisable.size() > 0) {
        QString title;
        QString message;
        QString noButton;
        QString yesButton;
        if (requiredToEnable.size() > 0 && requiredToDisable.size() > 0) {
            title = tr("Confirm toggle");
            message = tr("Toggling these mod(s) will cause changes to other mods.\n") +
                      tr("%n mod(s) will be enabled\n", "", requiredToEnable.size()) +
                      tr("%n mod(s) will be disabled\n", "", requiredToDisable.size()) +
                      tr("Do you want to automatically apply these related changes?\nIgnoring them may break the game.");
            noButton = tr("Only Toggle Selected");
            yesButton = tr("Toggle Required Mods");
        } else if (requiredToEnable.size() > 0) {
            title = tr("Confirm enable");
            message = tr("The enabled mod(s) require %n mod(s).\n", "", requiredToEnable.size()) +
                      tr("Would you like to enable them as well?\nIgnoring them may break the game.");
            noButton = tr("Only Enable Selected");
            yesButton = tr("Enable Required");
        } else {
            title = tr("Confirm disable");
            message = tr("The disabled mod(s) are required by %n mod(s).\n", "", requiredToDisable.size()) +
                      tr("Would you like to disable them as well?\nIgnoring them may break the game.");
            noButton = tr("Only Disable Selected");
            yesButton = tr("Disable Required");
        }

        auto box = CustomMessageBox::selectable(nullptr, title, message, QMessageBox::Warning,
                                                QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::No);
        box->button(QMessageBox::No)->setText(noButton);
        box->button(QMessageBox::Yes)->setText(yesButton);
        auto response = box->exec();
        if (!guard)
            return false;

        if (response == QMessageBox::Yes) {
            toEnable |= requiredToEnable;
            toDisable |= requiredToDisable;
        } else if (response == QMessageBox::Cancel) {
            return false;
        }
    }

    const auto disableList = toList(toDisable);
    if (disableList.size() != toDisable.size() || toList(toEnable).size() != toEnable.size())
        return false;
    auto disableStatus = toDisable.isEmpty() || ResourceFolderModel::setResourceEnabled(disableList, EnableAction::DISABLE);
    if (!guard)
        return false;
    const auto enableList = toList(toEnable);
    auto enableStatus = toEnable.isEmpty() || (enableList.size() == toEnable.size() && ResourceFolderModel::setResourceEnabled(enableList, EnableAction::ENABLE));
    return disableStatus && enableStatus;
}

QStringList ModFolderModel::dependencyNames(const Relations& edges, const QString& id) const
{
    QStringList req;
    const auto refs = edges.value(id);
    for (const auto& ref : refs) {
        if (currentRow(ref.data()) >= 0)
            req << ref->name();
    }
    return req;
}

QStringList ModFolderModel::requiresList(QString id)
{
    return dependencyNames(m_requires, id);
}

QStringList ModFolderModel::requiredByList(QString id)
{
    return dependencyNames(m_requiredBy, id);
}

bool ModFolderModel::deleteResources(const QModelIndexList& indexes)
{
    auto deleteInvalid = [this](QList<QPointer<Mod>>& mods) {
        for (auto it = mods.begin(); it != mods.end();) {
            auto mod = *it;
            // the QFileInfo::exists is used instead of mod->fileinfo().exists
            // because the later somehow caches that the file exists
            if (currentRow(mod.data()) < 0 || !QFileInfo::exists(mod->fileinfo().absoluteFilePath())) {
                it = mods.erase(it);
            } else {
                ++it;
            }
        }
    };
    auto rsp = ResourceFolderModel::deleteResources(indexes);
    for (auto mod : allMods()) {
        auto id = mod->mod_id();
        deleteInvalid(m_requiredBy[id]);
        deleteInvalid(m_requires[id]);
        if (mod->requiredByCount() != m_requiredBy[id].count() || mod->requiresCount() != m_requires[id].count()) {
            mod->setRequiredByCount(m_requiredBy[id].count());
            mod->setRequiresCount(m_requires[id].count());
            int row = m_resources_index[mod->internal_id()];
            emit dataChanged(index(row, RequiresColumn), index(row, RequiredByColumn));
        }
    }
    return rsp;
}
