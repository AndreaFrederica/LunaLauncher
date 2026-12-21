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

#pragma once

#include <QPointer>

#include <QAbstractListModel>
#include <QDir>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QString>

#include "Mod.h"
#include "ModCategoryStore.h"
#include "ResourceFolderModel.h"
#include "minecraft/Component.h"
#include "minecraft/mod/Resource.h"

class BaseInstance;
class QFileSystemWatcher;

/**
 * A legacy mod list.
 * Backed by a folder.
 */
class ModFolderModel : public ResourceFolderModel {
    Q_OBJECT
   public:
    bool supportsImage() const override { return true; }
    enum Columns {
        ActiveColumn = 0,
        NameColumn,
        VersionColumn,
        DateColumn,
        ProviderColumn,
        SizeColumn,
        SideColumn,
        LoadersColumn,
        McVersionsColumn,
        ReleaseTypeColumn,
        RequiresColumn,
        RequiredByColumn,
        CategoryColumn,
        FileNameColumn, NUM_COLUMNS
    };
    ModFolderModel(const QString& id, const QDir& dir, BaseInstance* instance, bool is_indexed, bool create_dir, QObject* parent = nullptr);

    QString id() const override { return m_id; }


    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    int columnCount(const QModelIndex& parent) const override;

    [[nodiscard]] ResourceFactory resourceFactory() const override { return &makeResource<Mod>; }
    [[nodiscard]] Task* createParseTask(Resource&) override;

    bool isValid();

    bool setResourceEnabled(const QModelIndexList& indexes, EnableAction action) override;
    bool deleteResources(const QModelIndexList& indexes) override;

    QModelIndexList getAffectedMods(const QModelIndexList& indexes, EnableAction action);

    RESOURCE_HELPERS(Mod)

   public:
    QStringList requiresList(QString id);
    QStringList requiredByList(QString id);
    QString categoryForResource(const Resource& resource) const override;
    QStringList categories() const { return m_categoryStore.categories(); }
    QJsonObject categoriesJson() const { return m_categoryStore.toJson(); }
    void reloadCategories();
    bool setCategoryFor(const QStringList& fileNames, const QString& category);
    bool addCategory(const QString& category);
    bool renameCategory(const QString& oldName, const QString& newName);
    bool removeCategory(const QString& category);

   private slots:
    void onParseSucceeded(int ticket, QString resource_id) override;
    void onParseFinished();

   private:
    const QString m_id;
    using Relations = QHash<QString, QList<QPointer<Mod>>>;
    Relations m_requiredBy;
    Relations m_requires;
    ModCategoryStore m_categoryStore;
    int currentRow(Mod* mod) const;
    QSet<Mod*> collectMods(const QSet<Mod*>& roots, const Relations& edges, bool enable) const;
    QStringList dependencyNames(const Relations& edges, const QString& id) const;
};
