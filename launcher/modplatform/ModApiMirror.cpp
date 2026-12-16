// SPDX-License-Identifier: GPL-3.0-only

#include "ModApiMirror.h"

#include "Application.h"
#include "BuildConfig.h"
#include "minecraft/MirrorDownload.h"
#include "net/Request.h"
#include "settings/SettingsObject.h"

namespace {

SettingsObject* effectiveSettings(SettingsObject* settings)
{
    if (settings)
        return settings;
    return APPLICATION ? APPLICATION->settings() : nullptr;
}

QString customBase(SettingsObject* settings, const QString& key)
{
    if (!settings)
        return {};
    QString base = settings->get(key).toString().trimmed();
    while (base.endsWith('/'))
        base.chop(1);
    return base;
}

}  // namespace

namespace ModApiMirror {

QString modrinthBaseUrl(SettingsObject* settings)
{
    settings = effectiveSettings(settings);
    if (!settings)
        return BuildConfig.MODRINTH_PROD_URL;

    switch (settings->get("ModrinthMirror").toInt()) {
        case MCIM:
            return QStringLiteral("https://mod.mcimirror.top/modrinth/v2");
        case Custom: {
            const QString base = customBase(settings, "ModrinthMirrorURL");
            return base.isEmpty() ? BuildConfig.MODRINTH_PROD_URL : base;
        }
        default:
            return BuildConfig.MODRINTH_PROD_URL;
    }
}

QString curseForgeBaseUrl(SettingsObject* settings)
{
    settings = effectiveSettings(settings);
    if (!settings)
        return BuildConfig.FLAME_BASE_URL;

    switch (settings->get("CurseForgeMirror").toInt()) {
        case MCIM:
            return QStringLiteral("https://mod.mcimirror.top/curseforge/v1");
        case Custom: {
            const QString base = customBase(settings, "CurseForgeMirrorURL");
            return base.isEmpty() ? BuildConfig.FLAME_BASE_URL : base;
        }
        default:
            return BuildConfig.FLAME_BASE_URL;
    }
}

QUrl officialFallbackUrl(const QUrl& url, SettingsObject* settings)
{
    if (!url.isValid())
        return {};

    const QString urlStr = url.toString();
    auto rewritePrefix = [&urlStr](const QString& mirrorBase, const QString& officialBase) -> QUrl {
        if (mirrorBase.isEmpty() || officialBase.isEmpty() || mirrorBase == officialBase)
            return {};
        // A custom reverse proxy may also serve game metadata and artifacts.
        // Never forward unrelated paths or query strings to a mod provider.
        if (!urlStr.startsWith(mirrorBase + QLatin1Char('/')))
            return {};
        const auto suffix = urlStr.mid(mirrorBase.size());
        const auto endpoint = suffix.section('?', 0, 0).section('/', 1, 1);
        static const QStringList modrinth{ "search", "project", "projects", "version", "versions", "version_file",
                                           "version_files", "tag", "user", "team", "collection", "updates" };
        static const QStringList curseforge{ "mods", "games", "categories", "fingerprints", "minecraft" };
        if ((officialBase == BuildConfig.MODRINTH_PROD_URL ? modrinth : curseforge).contains(endpoint))
            return QUrl(officialBase + suffix);
        return {};
    };

    if (auto fallback = rewritePrefix(modrinthBaseUrl(settings), BuildConfig.MODRINTH_PROD_URL); fallback.isValid())
        return fallback;
    if (auto fallback = rewritePrefix(curseForgeBaseUrl(settings), BuildConfig.FLAME_BASE_URL); fallback.isValid())
        return fallback;
    return {};
}

void configureFallback(Net::Request* request, SettingsObject* settings)
{
    if (!request)
        return;

    const QUrl current = request->url();
    const QUrl official = officialFallbackUrl(current, settings);
    if (!official.isValid() || official == current)
        return;

    if (MirrorDownload::isCircuitOpen(current.toString()) && !MirrorDownload::isCircuitOpen(official.toString())) {
        request->setUrl(official);
        request->setFallbackUrl(current);
    } else {
        request->setFallbackUrl(official);
    }
}

}  // namespace ModApiMirror
