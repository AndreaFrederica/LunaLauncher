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

#include "FlamePackIndex.h"

#include "Json.h"
#include "FlameModIndex.h"

namespace Flame::Parse {
Result<> loadIndexedPack(ModPlatform::IndexedPack& pack, const QJsonObject& obj)
{
    // Validate before updating an existing pack (which may already have versions and a body).
    TRY_INTO(const auto id, Json::requireIsType<int>(obj, "id"))
    TRY_INTO(const auto name, Json::requireIsType<QString>(obj, "name"))
    TRY_INTO(const auto slug, Json::requireIsType<QString>(obj, "slug"))

    const auto authors = obj["authors"].toArray();
    QList<ModPlatform::ModpackAuthor> parsedAuthors;
    for (qsizetype i = 0; i < authors.size(); ++i) {
        const auto field = QStringLiteral("authors[%1]").arg(i);
        TRY_INTO(const auto& author, Json::requireIsType<QJsonObject>(authors.at(i), field))
        ModPlatform::ModpackAuthor parsed;
        TRY_INTO(parsed.name, Json::requireIsType<QString>(author, "name", field + ".name"))
        TRY_INTO(parsed.url, Json::requireIsType<QString>(author, "url", field + ".url"))
        parsedAuthors.append(parsed);
    }

    pack.addonId = id;
    pack.provider = ModPlatform::ResourceProvider::FLAME;
    pack.name = name;
    pack.slug = slug;
    pack.websiteUrl = obj["links"].toObject()["websiteUrl"].toString();
    pack.description = obj["summary"].toString();
    const auto logo = obj["logo"].toObject();
    pack.logoName = logo["title"].toString();
    pack.logoUrl = logo["thumbnailUrl"].toString();
    if (pack.logoUrl.isEmpty())
        pack.logoUrl = logo["url"].toString();
    if (!parsedAuthors.isEmpty())
        pack.authors = std::move(parsedAuthors);

    pack.extraDataLoaded = false;
    FlameMod::loadURLs(pack, obj);
    return {};
}
}  // namespace Flame::Parse
