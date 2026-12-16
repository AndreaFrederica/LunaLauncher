// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QJsonArray>
#include <QJsonObject>

class LauncherApi;
struct InstanceStore;

namespace LauncherApiModel {
QJsonObject groupInstances(const QString& session, const QJsonArray& references, QString group);
QJsonObject storeStatusFields(const InstanceStore& store, bool exists);
}  // namespace LauncherApiModel

void registerLauncherApiStartup(LauncherApi& api);
void registerLauncherApiSettings(LauncherApi& api);
void registerLauncherApiStores(LauncherApi& api);
void registerLauncherApiInstalledResources(LauncherApi& api);
void registerLauncherApiAccounts(LauncherApi& api);
void registerLauncherApiInstanceManagement(LauncherApi& api);

// Preserve the wire format for schemas which omit an empty required list.
namespace ApiSchema {
inline QJsonObject stringProperty(const QString& description)
{
    return { { "type", "string" }, { "description", description } };
}

inline QJsonObject boolProperty(const QString& description, bool defaultValue = false)
{
    return { { "type", "boolean" }, { "description", description }, { "default", defaultValue } };
}

inline QJsonObject objectSchema(QJsonObject properties, QJsonArray required = {})
{
    QJsonObject schema{ { "type", "object" }, { "properties", properties }, { "additionalProperties", false } };
    if (!required.isEmpty())
        schema.insert("required", required);
    return schema;
}
}  // namespace ApiSchema
