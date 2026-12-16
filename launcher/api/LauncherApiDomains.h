// SPDX-License-Identifier: MPL-2.0

#pragma once

class LauncherApi;
class QJsonObject;
class QJsonArray;
QJsonObject launcherAccountSnapshot();
QJsonObject launcherUpdateSnapshot();
QJsonObject launcherUpdateBackups(bool prompt = false);
QJsonObject removeLauncherUpdateBackups(const QJsonArray& ids);

/** Register read/write domains that are shared by the GUI and alternate UIs. */
void registerLauncherApiDomains(LauncherApi& api);
