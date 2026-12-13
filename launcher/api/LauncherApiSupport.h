// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QCoreApplication>
#include <QEventLoop>
#include <QMap>
#include <QRegularExpression>
#include "api/LauncherApi.h"
#include "cli/UserInteraction.h"
#include "modplatform/ModIndex.h"
#include "tasks/Task.h"

namespace ApiSupport {
inline QJsonObject string(const QString& description) { return { { "type", "string" }, { "description", description } }; }
inline QJsonObject boolean() { return { { "type", "boolean" } }; }
inline QJsonObject strings() { return { { "type", "array" }, { "items", QJsonObject{ { "type", "string" } } } }; }
inline QJsonObject schema(QJsonObject properties, QJsonArray required = {})
{
    return { { "type", "object" }, { "properties", properties }, { "required", required }, { "additionalProperties", false } };
}

// Keep ownership with the caller. Tasks may already be running, finish in
// start(), or be destroyed by a model while the nested event loop is active.
inline bool waitForCompletion(LauncherApi* api, Task* task, UserInteraction& interaction, QString* error, const QString& fallback)
{
    QPointer<Task> guard(task);
    QEventLoop loop;
    QObject::connect(task, &Task::status, &loop, [&interaction](const QString& status) { interaction.status(status); });
    QObject::connect(task, &Task::finished, &loop, &QEventLoop::quit);
    QObject::connect(task, &QObject::destroyed, &loop, &QEventLoop::quit);
    if (api)
        api->trackTask(task);
    if (!task->isFinished() && !task->isRunning())
        task->start();
    if (guard && !guard->isFinished())
        loop.exec();
    if (api)
        api->clearTrackedTask(guard.data());
    if (guard && guard->wasSuccessful())
        return true;
    if (error)
        *error = guard && !guard->failReason().isEmpty() ? guard->failReason() : fallback;
    return false;
}

inline bool wait(LauncherApi& api, Task* task, UserInteraction& interaction, QString& error)
{
    if (!task) {
        error = QCoreApplication::translate("OperationService", "The operation did not create a task.");
        return false;
    }
    return waitForCompletion(&api, task, interaction, &error, QCoreApplication::translate("OperationService", "The operation was aborted."));
}

inline bool wait(LauncherApi& api, const Task::Ptr& task, UserInteraction& interaction, QString& error)
{
    if (!task) {
        // Some provider APIs report the reason through their callback before
        // returning a null task (for example, when a filter cannot be mapped
        // to a provider URL). Preserve that diagnostic instead of replacing
        // it with the generic task-creation message.
        if (error.isEmpty())
            error = QStringLiteral("The operation did not create a task.");
        return false;
    }
    return waitForCompletion(&api, task.get(), interaction, &error, QStringLiteral("The task was cancelled."));
}

inline bool identifier(const QString& value)
{
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.+\\-]*$"));
    return value.size() <= 256 && valid.match(value).hasMatch() && !value.contains("..");
}

inline const QMap<QString, ModPlatform::ModLoaderType>& modLoaders()
{
    static const QMap<QString, ModPlatform::ModLoaderType> values{
        { "neoforge", ModPlatform::NeoForge }, { "forge", ModPlatform::Forge }, { "cauldron", ModPlatform::Cauldron },
        { "liteloader", ModPlatform::LiteLoader }, { "fabric", ModPlatform::Fabric }, { "quilt", ModPlatform::Quilt },
        { "datapack", ModPlatform::DataPack }, { "babric", ModPlatform::Babric }, { "bta", ModPlatform::BTA },
        { "legacyfabric", ModPlatform::LegacyFabric }, { "ornithe", ModPlatform::Ornithe }, { "rift", ModPlatform::Rift },
        { "cleanroom", ModPlatform::Cleanroom } };
    return values;
}
inline const QMap<QString, ModPlatform::PluginLoaderType>& pluginLoaders()
{
    static const QMap<QString, ModPlatform::PluginLoaderType> values{
        { "paper", ModPlatform::Paper }, { "spigot", ModPlatform::Spigot }, { "bukkit", ModPlatform::Bukkit },
        { "purpur", ModPlatform::Purpur }, { "sponge", ModPlatform::Sponge }, { "velocity", ModPlatform::Velocity },
        { "waterfall", ModPlatform::Waterfall }, { "bungeecord", ModPlatform::BungeeCord } };
    return values;
}
template <typename Flags, typename Enum>
bool parseFlags(const QJsonValue& input, const QMap<QString, Enum>& known, Flags& flags)
{
    flags = {};
    if (!input.isArray())
        return false;
    for (const auto& item : input.toArray()) {
        const auto key = item.toString().toLower();
        if (!known.contains(key))
            return false;
        flags |= known.value(key);
    }
    return true;
}
template <typename Flags, typename Enum>
QJsonArray flagNames(Flags flags, const QMap<QString, Enum>& known)
{
    QJsonArray result;
    for (auto it = known.begin(); it != known.end(); ++it)
        if (flags.testFlag(it.value()))
            result.append(it.key());
    return result;
}
}  // namespace ApiSupport
