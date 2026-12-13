// SPDX-License-Identifier: MPL-2.0

#include "ApiTypes.h"

QJsonObject ApiOperation::toJson() const
{
    QJsonObject result{ { "name", name }, { "description", description }, { "apiVersion", 1 }, { "destructive", destructive } };
    if (!inputSchema.isEmpty()) {
        // Adapters may provide a compact key/description map while they are
        // being migrated from GUI code. Normalize it to the JSON Schema shape
        // consumed by MCP and future transports.
        if (inputSchema.contains("type")) {
            result.insert("inputSchema", inputSchema);
        } else {
            QJsonObject properties;
            for (auto it = inputSchema.constBegin(); it != inputSchema.constEnd(); ++it) {
                if (it.value().isObject()) {
                    // A compact adapter may provide a schema fragment without a
                    // type (for example an arbitrary JSON value). Preserve the
                    // fragment; a schema with only description/constraints is
                    // valid JSON Schema and accepts every JSON type.
                    properties.insert(it.key(), it.value());
                } else {
                    properties.insert(it.key(), QJsonObject{ { "type", "string" }, { "description", it.value().toString() } });
                }
            }
            result.insert("inputSchema", QJsonObject{ { "type", "object" }, { "properties", properties }, { "additionalProperties", false } });
        }
        // Keep MCP tools and API discovery in sync, including compact schemas.
        auto schema = result.value("inputSchema").toObject();
        auto properties = schema.value("properties").toObject();
        for (const auto key : { "instance", "sourceInstance", "targetInstance" }) {
            auto field = properties.value(key).toObject();
            if (field.value("type").toString() != "string")
                continue;
            field.insert("description", QStringLiteral("Prefer reference from instance.list (uuid:<32 hex> when available). ") +
                                        field.value("description").toString());
            properties.insert(key, field);
        }
        schema.insert("properties", properties);
        result.insert("inputSchema", schema);
    }
    if (!capability.isEmpty())
        result.insert("capability", capability);
    return result;
}

QJsonObject ApiResult::success(const QJsonValue& data)
{
    return { { "ok", true }, { "exitCode", 0 }, { "data", data } };
}

QJsonObject ApiResult::failure(const QString& message, int exitCode)
{
    return { { "ok", false }, { "exitCode", exitCode }, { "error", message } };
}
