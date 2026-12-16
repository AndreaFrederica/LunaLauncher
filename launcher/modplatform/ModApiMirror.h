// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>
#include <QUrl>

class SettingsObject;
namespace Net {
class Request;
}

namespace ModApiMirror {

enum Type { Official = 0, MCIM = 1, Custom = 2 };

QString modrinthBaseUrl(SettingsObject* settings = nullptr);
QString curseForgeBaseUrl(SettingsObject* settings = nullptr);

/// Return the official upstream API URL corresponding to a mirrored Modrinth or
/// CurseForge API request URL, or an invalid QUrl if the URL is not mirrored.
QUrl officialFallbackUrl(const QUrl& url, SettingsObject* settings = nullptr);

/// Attach the official API URL as a fallback on a mirrored API request (and
/// prefer official first if the mirror host is currently circuit-broken).
void configureFallback(Net::Request* request, SettingsObject* settings = nullptr);

}  // namespace ModApiMirror
