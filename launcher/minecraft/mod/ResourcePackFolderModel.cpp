// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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

#include "ResourcePackFolderModel.h"

#include <QIcon>
#include <QStyle>

#include "Version.h"

#include "minecraft/mod/tasks/LocalDataPackParseTask.h"

ResourcePackFolderModel::ResourcePackFolderModel(const QDir& dir, BaseInstance* instance, bool is_indexed, bool create_dir, QObject* parent)
    : ResourceFolderModel(dir, instance, is_indexed, create_dir, parent)
{
    m_column_names = QStringList({ "Enable", "Name", "Pack Format", "Last Modified", "Provider", "Size", "Version", "File Name" });
    m_column_names_translated =
        QStringList({ tr("Enable"), tr("Name"), tr("Pack Format"), tr("Last Modified"), tr("Provider"), tr("Size"), tr("Version"), tr("File Name") });
    m_column_sort_keys = { SortType::ENABLED, SortType::NAME, SortType::PACK_FORMAT,
                           SortType::DATE,    SortType::PROVIDER, SortType::SIZE, SortType::VERSION, SortType::FILENAME };
    m_column_resize_modes = { QHeaderView::Fixed, QHeaderView::Stretch,    QHeaderView::Interactive,
                              QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive };
    m_columnsHideable = { false, false, true, true, true, true, true, true };
}

QVariant ResourcePackFolderModel::data(const QModelIndex& index, int role) const
{
    if (!validateIndex(index))
        return {};

    int row = index.row();
    int column = index.column();
    if (role == Qt::DecorationRole)
        return resourceDecoration(index);

    if (column == VersionColumn && role == Qt::DisplayRole)
        return at(index.row()).version();
    if (column == FileNameColumn && role == Qt::DisplayRole)
        return at(index.row()).fileinfo().fileName();

    switch (role) {
        case Qt::BackgroundRole:
            return rowBackground(row);
        case Qt::DisplayRole: {
            if (column == PackFormatColumn) {
                const auto& resource = at(row);
                return resource.packFormatStr();
            }
            break;
        }
        case ThumbnailRole: {
            if (column == NameColumn) {
                const auto image = at(row).image({ 32, 32 }, Qt::KeepAspectRatio);
                return image.isNull() ? QIcon::fromTheme("resourcepacks").pixmap(32, 32) : image;
            }
            break;
        }
        case Qt::ToolTipRole: {
            if (column == PackFormatColumn) {
                //: The string being explained by this is in the format: ID (Lower version - Upper version)
                return tr("The resource pack format ID, as well as the Minecraft versions it was designed for.");
            }
            break;
        }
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

QVariant ResourcePackFolderModel::headerData(int section, [[maybe_unused]] Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && section == VersionColumn) {
        if (role == Qt::DisplayRole)
            return columnNames().at(section);
        if (role == Qt::ToolTipRole)
            return tr("The version of the resource.");
    }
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
                case PackFormatColumn:
                case DateColumn:
                case ProviderColumn:
                case SizeColumn:
                    return columnNames().at(section);
                default:
                    return {};
            }

        case Qt::ToolTipRole:
            switch (section) {
                case ActiveColumn:
                    return tr("Is the resource pack enabled?");
                case NameColumn:
                    return tr("The name of the resource pack.");
                case PackFormatColumn:
                    //: The string being explained by this is in the format: ID (Lower version - Upper version)
                    return tr("The resource pack format ID, as well as the Minecraft versions it was designed for.");
                case DateColumn:
                    return tr("The date and time this resource pack was last changed (or added).");
                case ProviderColumn:
                    return tr("The source provider of the resource pack.");
                case SizeColumn:
                    return tr("The size of the resource pack.");
                default:
                    return {};
            }
        default:
            return {};
    }
}

int ResourcePackFolderModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : NUM_COLUMNS;
}

Task* ResourcePackFolderModel::createParseTask(Resource& resource)
{
    return new LocalDataPackParseTask(resource.fileinfo());
}

void ResourcePackFolderModel::onParseSucceeded(int ticket, QString resourceId)
{
    const int row = m_resources_index.value(resourceId, -1);
    auto task = m_active_parse_tasks.value(ticket);
    if (!task || row < 0 || row >= size() || at(row).resolutionTicket() != ticket)
        return;
    static_cast<LocalDataPackParseTask*>(task.get())->applyTo(at(row));
    ResourceFolderModel::onParseSucceeded(ticket, resourceId);
}
