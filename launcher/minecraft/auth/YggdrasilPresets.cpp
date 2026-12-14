// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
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

#include "YggdrasilPresets.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include "Application.h"
#include "minecraft/auth/YggdrasilAddress.h"

static const QString CUSTOM_PRESETS_FILE = "yggdrasil-presets.json";

QVector<YggdrasilPreset> YggdrasilPresets::s_defaults;

void YggdrasilPresets::initDefaults()
{
    if (!s_defaults.isEmpty()) {
        return;
    }

    // Microsoft's official account service. It has no Yggdrasil URL; the UI
    // uses this entry to expose the official login flow next to third-party
    // authentication services.
    YggdrasilPreset official;
    official.name = QCoreApplication::translate("YggdrasilPresets", "Minecraft 官方服务器");
    official.sourceName = QCoreApplication::translate("YggdrasilPresets", "Microsoft");
    official.official = true;
    s_defaults.append(official);

    // LittleSkin - 国内常用的 Yggdrasil 皮肤站
    // LittleSkin uses /authserver/ prefix for refresh/validate, not /sessionserver/
    YggdrasilPreset littleSkin;
    littleSkin.name = QCoreApplication::translate("YggdrasilPresets", "LittleSkin");
    littleSkin.authUrl = "https://littleskin.cn/api/yggdrasil";
    littleSkin.sessionUrl = "https://littleskin.cn/api/yggdrasil";
    littleSkin.refreshEndpoint = "/authserver/refresh";
    littleSkin.validateEndpoint = "/authserver/validate";
    littleSkin.authenticateEndpoint = "/authserver/authenticate";
    littleSkin.profileEndpoint = "/sessionserver/session/minecraft/profile/{uuid}";
    s_defaults.append(littleSkin);

    // HelloSkin publishes its Yggdrasil API at this root.
    YggdrasilPreset helloSkin;
    helloSkin.name = QCoreApplication::translate("YggdrasilPresets", "HelloSkin");
    helloSkin.authUrl = "https://helloskin.cn/api/yggdrasil";
    helloSkin.sessionUrl = helloSkin.authUrl;
    helloSkin.sourceName = helloSkin.name;
    s_defaults.append(helloSkin);

    // Ely.by publishes an authlib-injector compatible API root.
    YggdrasilPreset elyBy;
    elyBy.name = QCoreApplication::translate("YggdrasilPresets", "Ely.by");
    elyBy.authUrl = "https://account.ely.by/api/authlib-injector";
    elyBy.sessionUrl = elyBy.authUrl;
    elyBy.sourceName = elyBy.name;
    s_defaults.append(elyBy);

    // Luna's bundled verification service. The service chooses an ephemeral
    // loopback port at login time, so the account does not need a fixed URL.
    YggdrasilPreset local;
    local.name = QCoreApplication::translate("YggdrasilPresets", "Luna 本地验证服务器");
    local.sourceName = QCoreApplication::translate("YggdrasilPresets", "Luna 本地验证服务器");
    local.managedLocal = true;
    s_defaults.append(local);
}

const QVector<YggdrasilPreset>& YggdrasilPresets::getDefaults()
{
    initDefaults();
    return s_defaults;
}

static QString getPresetsFilePath()
{
    auto dir = APPLICATION ? APPLICATION->dataRoot() : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(dir).absoluteFilePath(CUSTOM_PRESETS_FILE);
}

static QJsonArray loadCustomPresets()
{
    QFile file(getPresetsFilePath());
    if (!file.exists()) {
        return QJsonArray();
    }

    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Failed to open Yggdrasil presets file for reading:" << file.errorString();
        return QJsonArray();
    }

    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError) {
        qWarning() << "Failed to parse Yggdrasil presets file:" << error.errorString();
        return QJsonArray();
    }

    if (!doc.isArray()) {
        qWarning() << "Yggdrasil presets file root is not an array";
        return QJsonArray();
    }

    return doc.array();
}

static bool normalizePreset(YggdrasilPreset& preset)
{
    if (preset.name.trimmed().isEmpty())
        return false;
    if (preset.managedLocal || preset.official)
        return true;
    return YggdrasilAddress::normalize(preset.authUrl, preset.sessionUrl);
}

static bool saveCustomPresets(const QJsonArray& array)
{
    const auto path = getPresetsFilePath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Failed to open Yggdrasil presets file for writing:" << file.errorString();
        return false;
    }

    QJsonDocument doc(array);
    const auto bytes = doc.toJson();
    return file.write(bytes) == bytes.size() && file.commit();
}

bool YggdrasilPresets::addCustomPreset(const YggdrasilPreset& input, const QString& replaceName)
{
    auto preset = input;
    if (preset.name.trimmed().isEmpty() || !YggdrasilAddress::normalize(preset.authUrl, preset.sessionUrl))
        return false;

    auto array = loadCustomPresets();
    int replaceIndex = -1;
    for (int i = 0; i < array.size(); ++i)
        if (!replaceName.isEmpty() && array[i].toObject().value("name").toString() == replaceName)
            replaceIndex = i;
    if (!replaceName.isEmpty() && replaceIndex < 0)
        return false;

    // Check if a preset with the same name already exists
    for (const auto& value : array) {
        auto obj = value.toObject();
        if (obj.value("name").toString() == preset.name && obj.value("name").toString() != replaceName) {
            return false;
        }
    }

    QJsonObject obj;
    obj["name"] = preset.name;
    obj["authUrl"] = preset.authUrl;
    obj["sessionUrl"] = preset.sessionUrl;
    if (!preset.authenticateEndpoint.isEmpty()) {
        obj["authenticateEndpoint"] = preset.authenticateEndpoint;
    }
    if (!preset.refreshEndpoint.isEmpty()) {
        obj["refreshEndpoint"] = preset.refreshEndpoint;
    }
    if (!preset.validateEndpoint.isEmpty()) {
        obj["validateEndpoint"] = preset.validateEndpoint;
    }
    if (!preset.profileEndpoint.isEmpty()) {
        obj["profileEndpoint"] = preset.profileEndpoint;
    }
    if (!preset.oauthTokenEndpoint.isEmpty()) {
        obj["oauthTokenEndpoint"] = preset.oauthTokenEndpoint;
    }
    if (!preset.sourceName.isEmpty()) {
        obj["sourceName"] = preset.sourceName;
    }
    // Store token type as string for JSON serialization
    if (preset.tokenType == YggdrasilTokenType::OAuth) {
        obj["tokenType"] = "OAuth";
    } else {
        obj["tokenType"] = "Standard";
    }
    obj["managedLocal"] = preset.managedLocal;
    obj["official"] = preset.official;
    if (replaceIndex >= 0)
        array[replaceIndex] = obj;
    else
        array.append(obj);

    return saveCustomPresets(array);
}

bool YggdrasilPresets::removeCustomPreset(const QString& name)
{
    auto array = loadCustomPresets();
    QJsonArray newArray;

    for (const auto& value : array) {
        auto obj = value.toObject();
        if (obj.value("name").toString() != name) {
            newArray.append(obj);
        }
    }

    if (array.size() == newArray.size()) {
        return false;  // Nothing was removed
    }

    return saveCustomPresets(newArray);
}

QVector<YggdrasilPreset> YggdrasilPresets::getCustomPresets()
{
    QVector<YggdrasilPreset> presets;
    auto array = loadCustomPresets();

    for (const auto& value : array) {
        auto obj = value.toObject();
        YggdrasilPreset preset;
        preset.name = obj.value("name").toString();
        preset.authUrl = obj.value("authUrl").toString();
        preset.sessionUrl = obj.value("sessionUrl").toString();
        preset.authenticateEndpoint = obj.value("authenticateEndpoint").toString();
        preset.refreshEndpoint = obj.value("refreshEndpoint").toString();
        preset.validateEndpoint = obj.value("validateEndpoint").toString();
        preset.profileEndpoint = obj.value("profileEndpoint").toString();
        preset.oauthTokenEndpoint = obj.value("oauthTokenEndpoint").toString();
        preset.sourceName = obj.value("sourceName").toString();
        // Parse token type from string
        QString tokenTypeStr = obj.value("tokenType").toString();
        if (tokenTypeStr == "OAuth") {
            preset.tokenType = YggdrasilTokenType::OAuth;
        } else {
            preset.tokenType = YggdrasilTokenType::Standard;
        }
        preset.managedLocal = obj.value("managedLocal").toBool(false);
        preset.official = obj.value("official").toBool(false);
        if (!normalizePreset(preset)) {
            qWarning() << "Ignoring invalid custom Yggdrasil preset:" << preset.name;
            continue;
        }
        presets.append(preset);
    }

    return presets;
}

QVector<YggdrasilPreset> YggdrasilPresets::getAllPresets()
{
    QVector<YggdrasilPreset> presets;
    presets.append(getDefaults());
    presets.append(getCustomPresets());
    return presets;
}
