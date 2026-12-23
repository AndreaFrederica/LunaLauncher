// SPDX-License-Identifier: GPL-3.0-only

#include "LauncherApiNeo.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "LauncherApi.h"
#include "LauncherApiSupport.h"
#include "AsyncTaskRuntime.h"

void registerLauncherApiNeoOperations(LauncherApi& api)
{
    api.registerOperation({ "neo.task.start",
        "Start an asynchronous Neo UI task immediately. Independent resource keys run in parallel; conflicting keys queue.",
        ApiSupport::schema({ { "operation", ApiSupport::string("Any asynchronous operation: instance/import/update/launch/export/convert/world mutations, instance-store mutations, instance.store-transfer, startup data migration/switching, vanilla.loader.install, sync.profile mutations, java/account/resource/modpack/server operations.") },
                       { "parameters", QJsonObject{ { "type", "object" }, { "description", "Operation parameters." } } },
                       { "idempotencyKey", ApiSupport::string("Optional session-local retry key. Reuse only for the same operation; a different operation is rejected.") },
                       { "priority", ApiSupport::string("normal or high.") } }, { "operation", "parameters" }),
        "neo", true },
        [&api](const QJsonObject& p, UserInteraction& interaction) {
            auto parameters = p.value("parameters").toObject();
            if (p.contains("idempotencyKey") && !parameters.contains("idempotencyKey"))
                parameters.insert("idempotencyKey", p.value("idempotencyKey"));
            if (p.contains("priority") && !parameters.contains("priority"))
                parameters.insert("priority", p.value("priority"));
            return AsyncTaskRuntime::instance().start(p.value("operation").toString(), parameters, interaction, api.sessionId());
        });

    api.registerOperation({ "neo.task.status", "Read one asynchronous Neo task snapshot.", ApiSupport::schema({ { "taskId", ApiSupport::string("Neo task id.") } }, { "taskId" }), "neo" },
        [&api](const QJsonObject& p, UserInteraction&) { return AsyncTaskRuntime::instance().status(p.value("taskId").toString(), api.sessionId()); });

    api.registerOperation({ "neo.task.list", "List recent asynchronous Neo tasks.", ApiSupport::schema({}), "neo" },
        [&api](const QJsonObject&, UserInteraction&) { return AsyncTaskRuntime::instance().list(api.sessionId()); });

    api.registerOperation({ "neo.task.cancel", "Cancel one asynchronous Neo task or skip optional game downloads during a pack update.",
        ApiSupport::schema({ { "taskId", ApiSupport::string("Neo task id.") }, { "skipGameFiles", ApiSupport::boolean() } }, { "taskId" }), "neo", true },
        [&api](const QJsonObject& p, UserInteraction&) {
            return AsyncTaskRuntime::instance().cancel(p.value("taskId").toString(), api.sessionId(), p.value("skipGameFiles").toBool());
        });

    api.registerOperation({ "neo.task.respond", "Answer a pending task interaction.",
        ApiSupport::schema({ { "taskId", ApiSupport::string("Neo task id.") }, { "interactionId", ApiSupport::string("Pending interaction id.") },
                       { "value", QJsonObject{} }, { "cancel", QJsonObject{ { "type", "boolean" } } } },
                     { "taskId", "interactionId" }), "neo", true },
        [&api](const QJsonObject& p, UserInteraction&) { return AsyncTaskRuntime::instance().respond(p, api.sessionId()); });

    api.registerOperation({ "neo.task.capabilities", "Describe the asynchronous Neo task API and conflict policy.", ApiSupport::schema({}), "neo" },
        [](const QJsonObject&, UserInteraction&) {
            return QJsonObject{
                { "ok", true },
                { "data", QJsonObject{
                    { "parallel", true },
                    { "maxActive", AsyncTaskRuntime::maxActive },
                    { "operations", QJsonArray::fromStringList(AsyncTaskRuntime::operations()) },
                    { "conflictPolicy", "Resource writers queue per instance; independent instances may run concurrently. Exports share source reads but serialize on output. Instance lifecycle changes exclude content writes. Migration excludes all tasks. Nested API operations share interactive-install." },
                    { "sessionPolicy", "Progress is public. Interaction details, responses, cancellation and retry keys belong to the starting session." },
                } }
            };
        });
}
