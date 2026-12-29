// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>
#include <QJsonObject>
#include <QJsonDocument>

#include "net/Mode.h"
#include "tasks/Task.h"

namespace Meta {
class Version;
class VersionList;

namespace Cleanroom {
constexpr auto uid = "com.cleanroommc.cleanroom";
constexpr auto outlandsUid = "top.outlands.outlands";

QString effectiveUid(const QJsonObject& component, const QString& patchPath);
bool isUid(const QString& uid);
QString name(const QString& componentUid);
Task::Ptr downloadPackageTask(const QString& componentUid, const QString& version, QString& archivePath);
bool normalizeInstance(const QString& root);
bool normalizeInstance(const QString& root, QJsonDocument& packDocument);
Task::Ptr loadVersionListTask(VersionList* list, Net::Mode mode);
Task::Ptr loadVersionTask(Version* version, Net::Mode mode);
Task::Ptr updateInstanceTask(const QString& instanceRoot, const QString& componentUid, const QString& version);
}  // namespace Cleanroom
}  // namespace Meta
