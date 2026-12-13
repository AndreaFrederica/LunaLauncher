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
 */

#include "LocalResourceUpdateTask.h"

#include <utility>

#include "FileSystem.h"
#include "minecraft/mod/MetadataHandler.h"

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

LocalResourceUpdateTask::LocalResourceUpdateTask(const QDir& index_dir,
                                                 ModPlatform::IndexedPack project,
                                                 ModPlatform::IndexedVersion version,
                                                 bool lockUpdate)
    : m_index_dir(index_dir), m_project(std::move(project)), m_version(std::move(version)), m_lockUpdate(lockUpdate)
{
}

void LocalResourceUpdateTask::executeTask()
{
    // A started() handler can abort before Task::start() calls executeTask().
    if (!isRunning())
        return;

    const auto& index_dir = m_index_dir;
    // Ensure a '.index' folder exists in the mods folder, and create it if it does not
    if (!FS::ensureFolderPathExists(index_dir.path())) {
        emitFailed(QString("Unable to create index directory at %1!").arg(index_dir.absolutePath()));
        return;
    }

#ifdef Q_OS_WIN32
    std::wstring wpath = index_dir.path().toStdWString();
    if (index_dir.dirName().startsWith('.')) {
        SetFileAttributesW(wpath.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
    } else {
        // fix shaderpacks folder being hidden by Prism Launcher 10.0.1
        SetFileAttributesW(wpath.c_str(), FILE_ATTRIBUTE_NORMAL);
    }
#endif

    setStatus(tr("Updating index for resource:\n%1").arg(m_project.name));
    if (!isRunning())
        return;

    const auto old_metadata = Metadata::get(m_index_dir, m_project.addonId);
    const bool sameProject = old_metadata.isValid() && old_metadata.provider == m_project.provider
                             && old_metadata.project_id == m_project.addonId;
    auto pw_mod = Metadata::create(m_index_dir, m_project, m_version);
    if (sameProject && pw_mod.slug.isEmpty())
        pw_mod.slug = old_metadata.slug;

    if (!pw_mod.isValid()) {
        emitFailed(tr("Invalid metadata"));
        return;
    }

    pw_mod.lockUpdate = m_lockUpdate || (sameProject && old_metadata.lockUpdate);
    if (sameProject) {
        emit hasOldResource(old_metadata.name, old_metadata.filename);
        if (!isRunning())
            return;
    }

    if (!Metadata::update(m_index_dir, pw_mod)) {
        emitFailed(tr("Could not save metadata for %1.").arg(m_project.name));
        return;
    }
    emitSucceeded();
}

auto LocalResourceUpdateTask::abort() -> bool
{
    if (!isRunning())
        return false;

    emitAborted();
    return true;
}
