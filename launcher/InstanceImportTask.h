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

#pragma once

#include <QPointer>
#include <QFuture>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QTemporaryFile>
#include <QUrl>
#include <memory>
#include "InstanceTask.h"

class UserInteraction;

class InstanceImportTask : public InstanceTask {
    Q_OBJECT
   public:
    explicit InstanceImportTask(const QUrl& sourceUrl, QWidget* parent = nullptr, QMap<QString, QString>&& extra_info = {});
    InstanceImportTask(const QString& loaderUid, const QString& version, QWidget* parent = nullptr);
    virtual ~InstanceImportTask() = default;
    void setImportInteraction(UserInteraction& interaction) { m_interaction = &interaction; }
    void preserveVanillaSource(bool value) { m_preserveVanillaSource = value; }
    bool isLocalArchive() const { return m_sourceUrl.isLocalFile() && m_extra_info.isEmpty(); }
    QString vanillaSource() const { return m_vanillaSource; }
    bool abort() override;
    QList<Task*> getSubTasks() const override;

   protected:
    //! Entry point for tasks.
    virtual void executeTask() override;

   private:
    void processMultiMC();
    void processTechnic();
    void processFlame();
    void processModrinth();
    void processPCLPlain();
    void prepareLegacyJarMod();
    void finishImportEarly(const QString& error = {});
    void addPclCompatibilityWarning();

   private slots:
    void processZipPack();
    void extractFinished();
    void extractedFilesPrepared();

   private: /* data */
    QUrl m_sourceUrl;
    QString m_loaderUid;
    QString m_loaderVersion;
    QString m_archivePath;
    std::unique_ptr<QTemporaryFile> m_nestedArchive;
    QString m_nestedArchiveName;
    int m_nestedArchiveDepth = 0;
    bool m_pclWrapperDetected = false;
    QString m_archivePassphrase;
    QString m_pclPlainVersion;
    QString m_pclProfilePath;
    bool m_legacyJarMod = false;
    QJsonObject m_legacyBaseProfile;
    QString m_legacyBaseJar;
    bool m_preserveVanillaSource = false;
    QString m_vanillaSource;
    Task::Ptr m_task;
    enum class ModpackType {
        Unknown,
        MultiMC,
        Technic,
        Flame,
        Modrinth,
        PCLPlain,
    } m_modpackType = ModpackType::Unknown;

    // Extra info we might need, that's available before, but can't be derived from
    // the source URL / the resource it points to alone.
    QMap<QString, QString> m_extra_info;

    // FIXME: nuke
    UserInteraction* m_interaction = nullptr;
    QPointer<QWidget> m_parent;
    void downloadFromUrl();
};
