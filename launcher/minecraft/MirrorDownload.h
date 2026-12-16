// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2025 TheKodeToad <TheKodeToad@proton.me>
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

#include <QString>
#include <QList>
#include <array>

class SettingsObject;
namespace Net { class Request; }

class MirrorDownload {
public:
    enum MirrorType : int {
        Official,  // Use Mojang's official servers
        BMCLAPI,   // Use BMCLAPI mirror
        Custom,    // User-specified URLs
        FastMCMirror,  // Use FastMinecraftMirror
        HKMC,  // Use the HKMC BMCLAPI-compatible mirror
        First = Official,
        Last = HKMC
    };

    struct MirrorTypeInfo {
        const QString name;
        const QString defaultMetaUrl;
        const QString defaultAssetsUrl;
        const QString defaultLibrariesUrl;
        const QString defaultFMLLibsUrl;
    };

    /// Effective mirror endpoints for the current settings.
    struct ResolvedMirror {
        MirrorType type = Official;

        /// Base for launcher.mojang.com, piston-*.mojang.com, launchermeta.mojang.com
        /// and s3.amazonaws.com/Minecraft.Download (all keep their original path).
        QString mojangBase;

        /// Maven root for libraries.minecraft.net and the mod loader Maven repositories.
        QString librariesBase;

        /// Base for resources.download.minecraft.net.
        QString assetsBase;

        /// Base for meta.fabricmc.net.
        QString fabricMetaBase;

        /// Base for meta.quiltmc.org.
        QString quiltMetaBase;

        /// Base for the legacy FML libraries.
        QString fmlLibsBase;

        /// Base for authlib-injector.yushi.moe.
        QString authlibInjectorBase;

        /// Optional replacement base for cdn.modrinth.com (mod file downloads).
        /// Independent of the Mojang mirror type: it is configured on its own.
        QString modrinthCdnBase;

        bool isOfficial() const { return type == Official; }
        bool isEmpty() const { return mojangBase.isEmpty() && librariesBase.isEmpty() && assetsBase.isEmpty(); }
    };

    static const std::array<MirrorTypeInfo, 5> MirrorTypes;

    /// Build the effective mirror configuration from settings. A null settings object
    /// resolves to the official servers.
    static ResolvedMirror resolve(SettingsObject* settings);

    /// Rewrite a download URL according to the given mirror configuration.
    static QString rewriteUrl(const QString& url, const ResolvedMirror& mirror);

    /// Return mirror candidates ordered by the configured priority and cached
    /// health measurements. The first item is the URL used for a download.
    static QList<QString> rewriteUrls(const QString& url, const ResolvedMirror& mirror);

    /// Return the complete ordered download chain, including the original
    /// upstream URL as the final fallback. An empty mirror match therefore
    /// still produces the official URL.
    static QList<QString> downloadUrls(const QString& url, const ResolvedMirror& mirror);

    /// Install every remaining URL from downloadUrls() as fallbacks on a
    /// request whose current URL is the first item in that list.
    static void configureFallbacks(Net::Request* request, const QString& officialUrl, const ResolvedMirror& mirror);

    /// Record a runtime download or integrity failure for a candidate URL so
    /// subsequent requests temporarily deprioritize/circuit-break that host.
    static void reportFailure(const QString& url, int httpStatus = 0, bool integrityFailure = false);

    /// Record a runtime success for a candidate URL to clear circuit-breaker penalties.
    static void reportSuccess(const QString& url);

    /// Return true if the URL's host is currently in a circuit-breaker cooldown window.
    static bool isCircuitOpen(const QString& url);

    /// Clear cached probe latency and runtime circuit-breaker state (for tests).
    static void resetHealthState();

    /// Convenience overload that resolves the mirror from the given settings first.
    static QString rewriteUrl(const QString& url, SettingsObject* settings);
};
