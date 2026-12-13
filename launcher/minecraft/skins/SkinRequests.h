// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2026 Trial97 <alexandru.tripon97@gmail.com>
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

#pragma once

#include <QStringList>
#include <QTemporaryDir>
#include <memory>

#include "Result.h"
#include "net/Request.h"

struct MinecraftProfile;
class SkinList;

// Local files need no task. Remote imports own their staging directory until
// the caller finishes waiting and explicitly commits the validated image.
class SkinImportRequest {
   public:
    explicit SkinImportRequest(const QString& path) : m_path(path) {}
    static Result<SkinImportRequest> fromUrl(const QString& url);
    static Result<SkinImportRequest> fromUsername(const QString& username);

    Task* task() const { return m_task.get(); }
    Result<QString> install(SkinList& list, const QString& name, const QStringList& availableCapes) const;

   private:
    SkinImportRequest();
    std::unique_ptr<QTemporaryDir> m_staging;
    QString m_path;
    QString m_defaultName;
    Task::Ptr m_task;
    const MinecraftProfile* m_profile = nullptr;  // Owned by the profile RPC sink in m_task.
};

Net::Request::Ptr makeSkinDeleteRequest(const QString& token);

Net::Request::Ptr makeSkinUploadRequest(const QString& token, const QString& path, const QString& variant);

Net::Request::Ptr makeCapeChangeRequest(const QString& token, const QString& capeId);
