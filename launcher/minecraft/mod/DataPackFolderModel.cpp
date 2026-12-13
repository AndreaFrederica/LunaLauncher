// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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

#include "DataPackFolderModel.h"

#include <QIcon>
#include <QStyle>

#include "Version.h"

#include "minecraft/mod/tasks/LocalDataPackParseTask.h"

DataPackFolderModel::DataPackFolderModel(const QString& dir, BaseInstance* instance, bool is_indexed, bool create_dir, QObject* parent)
    : ResourceFolderModel(QDir(dir), instance, is_indexed, create_dir, parent)
{
    m_column_names = { "Enable", "Name", "Version", "Pack Format", "Last Modified", "Size", "File Name" };
    m_column_names_translated = { tr("Enable"), tr("Name"), tr("Version"), tr("Pack Format"), tr("Last Modified"), tr("Size"), tr("File Name") };
    m_column_sort_keys = { SortType::ENABLED, SortType::NAME, SortType::VERSION, SortType::PACK_FORMAT,
                           SortType::DATE, SortType::SIZE, SortType::FILENAME };
    m_column_resize_modes = { QHeaderView::Fixed, QHeaderView::Stretch, QHeaderView::Interactive,
                              QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive, QHeaderView::Interactive };
    m_columnsHideable = { false, false, true, true, true, true, true };
}

QVariant DataPackFolderModel::data(const QModelIndex& index, int role) const
{
    if (!validateIndex(index))
        return {};

    int row = index.row();
    int column = index.column();
    if (role == Qt::DecorationRole)
        return resourceDecoration(index);

    switch (role) {
        case Qt::BackgroundRole:
            return rowBackground(row);
        case Qt::DisplayRole:
            switch (column) {
                case VersionColumn:
                    return at(row).version();
                case FileNameColumn:
                    return at(row).fileinfo().fileName();
                case PackFormatColumn: {
                    const auto& resource = at(row);
                    return resource.packFormatStr();
                }
            }
            break;
        case ThumbnailRole: {
            if (column == NameColumn) {
                const auto image = at(row).image({ 32, 32 }, Qt::KeepAspectRatio);
                return image.isNull() ? QIcon::fromTheme("datapacks").pixmap(32, 32) : image;
            }
            break;
        }
        case Qt::ToolTipRole: {
            if (column == PackFormatColumn) {
                //: The string being explained by this is in the format: ID (Lower version - Upper version)
                return tr("The data pack format ID, as well as the Minecraft versions it was designed for.");
            }
            break;
        }
    }

    // Pack format is specific to this model, even though its index matches Provider in the base.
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
        case VersionColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::VersionColumn);
            break;
        case SizeColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::SizeColumn);
            break;
        case FileNameColumn:
            mappedIndex = index.siblingAtColumn(ResourceFolderModel::FileNameColumn);
            break;
    }

    if (mappedIndex.isValid()) {
        return ResourceFolderModel::data(mappedIndex, role);
    }

    return {};
}

QVariant DataPackFolderModel::headerData(int section, [[maybe_unused]] Qt::Orientation orientation, int role) const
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
                case SizeColumn:
                    return columnNames().at(section);
                default:
                    return {};
            }

        case Qt::ToolTipRole:
            switch (section) {
                case ActiveColumn:
                    return tr("Is the data pack enabled? (Only valid for ZIPs)");
                case NameColumn:
                    return tr("The name of the data pack.");
                case PackFormatColumn:
                    //: The string being explained by this is in the format: ID (Lower version - Upper version)
                    return tr("The data pack format ID, as well as the Minecraft versions it was designed for.");
                case DateColumn:
                    return tr("The date and time this data pack was last changed (or added).");
                case SizeColumn:
                    return tr("The size of the data pack.");
                default:
                    return {};
            }
        default:
            return {};
    }
}

int DataPackFolderModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : NUM_COLUMNS;
}

ResourceFolderModel::ResourceFactory DataPackFolderModel::resourceFactory() const
{
    return &makeResource<DataPack>;
}

Task* DataPackFolderModel::createParseTask(Resource& resource)
{
    return new LocalDataPackParseTask(resource.fileinfo());
}

void DataPackFolderModel::onParseSucceeded(int ticket, QString resourceId)
{
    const int row = m_resources_index.value(resourceId, -1);
    auto task = m_active_parse_tasks.value(ticket);
    if (!task || row < 0 || row >= size() || at(row).resolutionTicket() != ticket)
        return;
    static_cast<LocalDataPackParseTask*>(task.get())->applyTo(at(row));
    ResourceFolderModel::onParseSucceeded(ticket, resourceId);
}
