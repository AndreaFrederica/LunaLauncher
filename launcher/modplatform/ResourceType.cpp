// SPDX-FileCopyrightText: 2022 Rachel Powers <508861+Ryex@users.noreply.github.com>
//
// SPDX-License-Identifier: GPL-3.0-only

/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Rachel Powers <508861+Ryex@users.noreply.github.com>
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

#include "ResourceType.h"

namespace ModPlatform {
namespace ResourceTypeUtils {

QString getName(ResourceType type)
{
    switch (type) {
        case ResourceType::ResourcePack: return QObject::tr("resource pack");
        case ResourceType::TexturePack: return QObject::tr("texture pack");
        case ResourceType::DataPack: return QObject::tr("data pack");
        case ResourceType::ShaderPack: return QObject::tr("shader pack");
        case ResourceType::World: return QObject::tr("world save");
        case ResourceType::Mod: return QObject::tr("mod");
        case ResourceType::Plugin: return QObject::tr("plugin");
        case ResourceType::Modpack: return QObject::tr("modpack");
        case ResourceType::Screenshots: return QObject::tr("screenshots");
        case ResourceType::Unknown: break;
    }
    return QObject::tr("unknown");
}

}  // namespace ResourceTypeUtils
}  // namespace ModPlatform
