// SPDX-License-Identifier: GPL-3.0-only

#include "AsyncTaskRuntime.h"
#include "api/LittleSkinApi.h"

#include <QDateTime>
#include <QDebug>
#include <QEventLoop>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QMap>
#include <QPointer>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QUrl>

#include <limits>
#include <memory>
#include <utility>

#include "Application.h"
#include "BaseInstance.h"
#include "FileSystem.h"
#include "minecraft/PackProfile.h"
#include "net/Mode.h"
#include "java/download/ManifestDownloadTask.h"
#include "java/download/ArchiveDownloadTask.h"
#include "tasks/SequentialTask.h"
#include "tasks/TaskProgressSnapshot.h"
#include "api/InstanceExportTask.h"
#include "api/LauncherApi.h"
#include "api/LauncherApiObjects.h"
#include "api/InstanceCollaboration.h"
#include "InstanceList.h"
#include "InstanceTask.h"
#include "minecraft/auth/AccountList.h"
#include "minecraft/auth/MinecraftAccount.h"
#include "minecraft/auth/AuthFlow.h"
#include "minecraft/auth/LocalYggdrasil.h"
#include "DesktopServices.h"
#include "cli/ScopedUserInteraction.h"
#include "settings/SettingsObject.h"
#include "api/ResourceModelSupport.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/PluginFolderModel.h"
#include "minecraft/mod/ResourceFolderModel.h"
#include "meta/CleanroomMeta.h"
#include "net/Request.h"
#include "net/NetJob.h"
#include "server/ServerInstance.h"
#include "SyncProfile.h"
#include "VanillaConversionTask.h"

namespace {

// The UI uses short loader names, while PackProfile and metadata providers
// use the component UID. Keep the async API on the same canonical identifiers
// as LauncherApiInstances and the legacy installer.
QString loaderUid(QString loader)
{
    loader = loader.trimmed().toLower();
    static const QHash<QString, QString> aliases{ { "minecraft", "net.minecraft" },
                                                  { "fabric", "net.fabricmc.fabric-loader" },
                                                  { "quilt", "org.quiltmc.quilt-loader" },
                                                  { "forge", "net.minecraftforge" },
                                                  { "neoforge", "net.neoforged" },
                                                  { "cleanroom", "com.cleanroommc.cleanroom" },
                                                  { "outlands", "top.outlands.outlands" },
                                                  { "liteloader", "com.mumfrey.liteloader" } };
    return aliases.value(loader, loader);
}

std::shared_ptr<ResourceFolderModel> findResourceModel(BaseInstance* instance, QString kind, const QString& world = {})
{
    kind = kind.toLower().remove('-').remove('_');
    if (!world.isEmpty()) return ApiSupport::worldDataPacks(instance, kind, world);
    if (auto server = dynamic_cast<ServerInstance*>(instance)) {
        if (kind == "mods") return std::static_pointer_cast<ResourceFolderModel>(server->loaderModList());
        if (kind == "plugins") return std::static_pointer_cast<ResourceFolderModel>(server->pluginList());
        return nullptr;
    }
    static const QMap<QString, int> indexes{ { "mods", 0 },           { "coremods", 1 },           { "nilmods", 2 },
                                             { "resourcepacks", 3 },  { "texturepacks", 4 },       { "shaderpacks", 5 },
                                             { "yesstevemodels", 6 }, { "customplayermodels", 7 }, { "schematics", 8 },
                                             { "datapacks", 9 } };
    if (!indexes.contains(kind)) return nullptr;
    const auto client = dynamic_cast<MinecraftInstance*>(instance);
    if (!client) return nullptr;
    const auto lists = client->resourceLists();
    const auto index = indexes.value(kind);
    return index < lists.size() ? lists.at(index) : nullptr;
}

MinecraftAccountPtr findAccount(const QString& reference)
{
    return APPLICATION->accounts()->resolveAccount(reference);
}

using LauncherApiModel::InstanceObject;

bool stillBound(const QPointer<BaseInstance>& target, const QString& reference)
{
    return target && InstanceObject::referenceFor(target.data()) == reference &&
           APPLICATION->instances()->getInstanceByIdOrUuid(reference) == target.data();
}

// Compare effective endpoints again at dispatch, including saved profiles.
// A legacy ID that was offline at admission must not silently become a new target.
QStringList profileBindings(const QJsonObject& parameters)
{
    const auto profile = parameters.contains("profile")
        ? SyncProfile::fromJson(parameters.value("profile").toObject())
        : SyncEngine::loadProfile(APPLICATION->dataRoot(), parameters.value("id").toString());
    QStringList keys{ profile.clientInstanceId, profile.serverInstanceId };
    keys.append(profile.serverInstanceIds);
    for (auto& key : keys) {
        auto* model = APPLICATION->instances()->getInstanceByIdOrUuid(key);
        key = model ? InstanceObject::referenceFor(model) : "offline:" + key;
    }
    return keys;
}

int autoSyncAfterUpdate(const QPointer<BaseInstance>& updated, const QString& reference, const QString& sessionId,
                        const QHash<QString, QPointer<BaseInstance>>& legacyEndpoints,
                        const QHash<QString, int>& readers, const QSet<QString>& writers)
{
    if (!stillBound(updated, reference) || sessionId.isEmpty())
        return 0;
    int applied = 0;
    const auto profileDir = QDir(APPLICATION->dataRoot()).filePath(QStringLiteral("sync-profiles"));
    for (const auto& file : QDir(profileDir).entryInfoList({ QStringLiteral("*.json") }, QDir::Files | QDir::Readable)) {
        QString error;
        auto profile = SyncEngine::loadProfile(APPLICATION->dataRoot(), file.completeBaseName(), &error);
        if (!error.isEmpty() || !profile.autoAfterUpdate || !stillBound(updated, reference)) continue;
        auto* list = APPLICATION->instances();
        // A profile may predate UUIDs. Only upgrade a legacy ID when it still
        // denotes the same live object that was present at update admission.
        const auto bind = [&](QString& key, QString& legacy) -> BaseInstance* {
            auto* model = list->getInstanceByIdOrUuid(key);
            if (!model || (!InstanceList::hasUuidPrefix(key) && legacyEndpoints.value(key).data() != model)) return nullptr;
            legacy = model->id();
            key = InstanceObject::referenceFor(model);
            return model;
        };
        auto* client = bind(profile.clientInstanceId, profile.legacyClientId);
        auto* server = bind(profile.serverInstanceId, profile.legacyServerId);
        if (!client || !server || client == server || (client != updated.data() && server != updated.data())) continue;
        if (profile.legacyServerIds.size() != profile.serverInstanceIds.size()) continue;
        for (qsizetype i = 0; i < profile.serverInstanceIds.size(); ++i)
            bind(profile.serverInstanceIds[i], profile.legacyServerIds[i]);
        // Use the same resource key as queued jobs, never a legacy compatibility field.
        const auto peer = "instance:" + InstanceObject::referenceFor(client == updated.data() ? server : client).toCaseFolded();
        if (readers.contains(peer) || writers.contains(peer)) continue;
        auto& shared = InstanceCollaboration::instance();
        QString token;
        if (!shared.begin(sessionId, "sync.profile.apply", { { "id", profile.id } }, token).isEmpty()) continue;
        bool committed = false;
        const auto release = qScopeGuard([&] { shared.end(token, committed); });
        if (client->isRunning() || server->isRunning() || !list->isInstanceWritable(client->id()) || !list->isInstanceWritable(server->id()))
            continue;
        const auto plan = SyncEngine::plan(profile, client->gameRoot(), server->gameRoot());
        if (!plan.valid || !plan.conflicts.isEmpty())
            continue;
        committed = SyncEngine::apply(profile, plan, client->gameRoot(), server->gameRoot(), &error);
        if (committed && SyncEngine::saveProfile(APPLICATION->dataRoot(), profile, &error)) ++applied;
    }
    return applied;
}

/**
 * Adapt the synchronous headless API operations to the event-driven Neo task
 * runtime.  The pack APIs already own the provider-specific install tasks and
 * cancellation logic; keeping them behind this proxy means every provider
 * follows the same task lifecycle as instance imports and resource installs.
 */
bool catalogDownload(const QString& op, const QJsonObject& p)
{
    return op == "resource.install-version" ||
           (op == "resource.install-with-dependencies" && p.value("kind").toString() != "worlds");
}

bool parallelInstall(const QString& op, const QJsonObject& p)
{
    return catalogDownload(op, p) || op == "instance.import" || op == "modpack.install" || op == "instance.create";
}

class ApiOperationTask final : public Task {
   public:
    ApiOperationTask(QString operation, QJsonObject parameters, bool allowEmbeddedDownloadPage, const QString& sessionId)
        : m_operation(std::move(operation)), m_parameters(std::move(parameters)), m_allowEmbeddedDownloadPage(allowEmbeddedDownloadPage)
    {
        m_api.setSessionId(sessionId);
        setAbortable(true);
    }

    bool abort() override
    {
        m_cancelled = true;
        m_pendingInput = {};
        m_answer = QJsonValue();
        if (m_inputLoop) m_inputLoop->quit();
        m_api.cancelCurrent();
        return true;
    }

    QString deviceUrl, deviceCode;
    int deviceExpiresIn = 0;
    QJsonObject pendingInteraction() const { return m_pendingInput; }
    QString resultReference() const { return m_resultReference; }
    QString resultId() const { return m_resultId; }
    QString resultErrorCode() const { return m_resultErrorCode; }
    QJsonArray resultWarnings() const { return m_response.value("data").toObject().value("warnings").toArray(); }
    Task* skippableDownload() const
    {
        if (m_operation != "instance.managed-pack.update") return nullptr;
        // Follow the staging wrapper and import task to the active pack creation task.
        auto* root = m_api.currentTask();
        for (auto* step = root; step && step->canAbort();) {
            if (auto* pack = dynamic_cast<InstanceTask*>(step); pack && pack->canSkipGameFiles()) return root;
            const auto children = step->getSubTasks();
            if (children.size() != 1) break;
            step = children.first();
        }
        return nullptr;
    }
    QString resultRoot() const { return m_resultRoot; }

    QJsonObject respond(const QJsonObject& parameters)
    {
        if (m_cancelled || !m_inputLoop || m_pendingInput.isEmpty() ||
            parameters.value("interactionId").toString() != m_pendingInput.value("interactionId").toString())
            return { { "ok", false }, { "error", "No matching pending task interaction." } };
        const auto answer = parameters.value("value");
        if (!parameters.value("cancel").toBool()) {
            const auto choices = m_pendingInput.value("choices");
            if ((!choices.isArray() && !answer.isString()) ||
                (choices.isArray() && (!answer.isDouble() || answer.toDouble() != answer.toInt(-1) ||
                 answer.toInt(-1) < 0 || answer.toInt() >= choices.toArray().size())))
                return { { "ok", false }, { "error", "Expected text or a valid choice index." } };
            if (choices.isArray() && choices.toArray().at(answer.toInt()).toObject().value("disabled").toBool())
                return { { "ok", false }, { "error", tr("The selected version did not pass validation.") } };
        }
        m_answer = parameters.value("cancel").toBool() ? QJsonValue() : answer;
        if (m_pendingInput.value("context").toObject().value("type") == "untrusted-pack" && m_answer.toInt(-1) != 1)
            m_cancelled = true;
        m_pendingInput = {};
        m_inputLoop->quit();
        return { { "ok", true }, { "data", QJsonObject{ { "accepted", true } } } };
    }

    QJsonValue ask(QJsonObject context)
    {
        if (m_cancelled || m_inputLoop) return {};
        QEventLoop loop;
        m_answer = QJsonValue();
        context.insert("interactionId", QUuid::createUuid().toString(QUuid::WithoutBraces));
        m_pendingInput = context;
        m_inputLoop = &loop;
        setStatus(context.value("type").toString() == "restricted-downloads" ?
                  tr("Waiting for restricted downloads and confirmation") : tr("Waiting for input"));
        if (!m_pendingInput.isEmpty() && !m_cancelled) loop.exec();
        m_inputLoop = nullptr;
        m_pendingInput = {};
        if (m_cancelled) return {};
        return std::exchange(m_answer, QJsonValue());
    }

    QList<Task*> getSubTasks() const override
    {
        return m_child ? QList<Task*>{ m_child.data() } : QList<Task*>{};
    }

   protected:
    void executeTask() override
    {
        class Interaction final : public UserInteraction {
           public:
            explicit Interaction(ApiOperationTask* owner) : m_owner(owner) {}
            bool supportsEmbeddedDownloadPage() const override { return m_owner->m_allowEmbeddedDownloadPage; }
            void status(const QString& message) override { m_owner->setStatus(message); }
            void deviceCode(const QString& url, const QString& code, int expiresIn) override
            {
                m_owner->deviceUrl = url;
                m_owner->deviceCode = code;
                m_owner->deviceExpiresIn = expiresIn;
                m_owner->setStatus(QObject::tr("Waiting for browser authorization"));
            }
            std::optional<QString> input(const QString& prompt, bool secret) override
            {
                const auto answer = m_owner->ask({ { "type", "input" }, { "prompt", prompt }, { "secret", secret } });
                return answer.isString() ? std::optional<QString>(answer.toString()) : std::nullopt;
            }
            bool supportsAccountForm() const override { return true; }
            std::optional<QString> inputWithContext(const QString& prompt, const QJsonObject& context) override
            {
                auto request = context;
                request.insert("prompt", prompt);
                const auto answer = m_owner->ask(request);
                return answer.isString() ? std::optional<QString>(answer.toString()) : std::nullopt;
            }
            std::optional<int> select(const QString& prompt, const QJsonArray& choices) override
            {
                return selectWithContext(prompt, choices, {});
            }
            std::optional<int> selectWithContext(const QString& prompt, const QJsonArray& choices, const QJsonObject& context) override
            {
                QJsonObject request{ { "type", "select" }, { "prompt", prompt }, { "choices", choices } };
                // The structured list is already included in every task poll.
                if (context.value("type") == "untrusted-pack") request.insert("prompt", prompt.section('\n', 0, 0));
                if (!context.isEmpty()) request.insert("context", context);
                const auto answer = m_owner->ask(request);
                return answer.isDouble() ? std::optional<int>(answer.toInt()) : std::nullopt;
            }

           private:
            ApiOperationTask* m_owner = nullptr;
        };
        m_interaction = std::make_unique<Interaction>(this);
        m_api.deferInstall = parallelInstall(m_operation, m_parameters);

        QTimer bridge;
        bridge.setInterval(100);
        connect(&bridge, &QTimer::timeout, this, &ApiOperationTask::bridgeProgress);
        bridge.start();
        m_response = m_api.execute(m_operation, m_parameters, *m_interaction);
        bridge.stop();
        advance();
    }

    void bridgeProgress()
    {
        auto* child = m_api.currentTask();
        if (!child || child == this || child == m_child.data())
            return;
        if (m_child) disconnect(m_child, nullptr, this, nullptr);
        m_step_progress.clear();
        m_child = child;
        setStatus(child->getStatus());
        setDetails(child->getDetails());
        setProgress(child->getProgress(), child->getTotalProgress());
        setTransferRate(child->getTransferRate());
        connect(child, &Task::status, this, &Task::setStatus, Qt::UniqueConnection);
        connect(child, &Task::details, this, &Task::setDetails, Qt::UniqueConnection);
        connect(child, &Task::progress, this, &Task::setProgress, Qt::UniqueConnection);
        connect(child, &Task::transferRate, this, &Task::setTransferRate, Qt::UniqueConnection);
        connect(child, &Task::stepProgress, this, &Task::propagateStepProgress, Qt::UniqueConnection);
    }

    // Only one step holds paths at a time, so overlapping dependency graphs
    // cannot deadlock. All reservations and model callbacks run on the Qt thread.
    void advance()
    {
        if (!m_cancelled && m_response.value("ok").toBool() && !m_api.installSteps.isEmpty()) {
            const auto& step = m_api.installSteps.first();
            for (const auto& key : step.keys) {
                if (s_paths.contains(key)) {
                    QTimer::singleShot(80, this, &ApiOperationTask::advance);
                    return;
                }
            }
            m_step = step.create();
            if (!m_step) {
                m_response = ApiResult::failure("File already exists; set replace=true to replace it.");
                advance();
                return;
            }
            for (const auto& key : step.keys) s_paths.insert(key);
            m_api.trackTask(m_step.get());
            bridgeProgress();
            connect(m_step.get(), &Task::finished, this, [this] {
                for (const auto& key : m_api.installSteps.first().keys) s_paths.remove(key);
                if (!m_step->wasSuccessful())
                    m_response = ApiResult::failure(m_step->failReason());
                else if (!m_cancelled && m_api.installResult)
                    m_response = m_api.installResult();
                m_step.reset();
                m_api.installSteps.removeFirst();
                advance();
            }, Qt::QueuedConnection);
            ScopedUserInteraction scope(*m_interaction, [this] { return m_cancelled; });
            m_step->start();
            return;
        }
        const auto result = m_response;
        if (!m_api.installLease.isEmpty())
            InstanceCollaboration::instance().end(m_api.installLease, !m_cancelled && result.value("ok").toBool());
        m_resultErrorCode = result.value("errorCode").toString();
        if (m_cancelled || m_api.isCancellationRequested()) {
            emitAborted();
        } else if (result.value("ok").toBool() &&
                   !(m_operation == "resource.install-with-dependencies" && !result.value("data").toObject().value("complete").toBool())) {
            // Keep only the returned identity, not the full (possibly private) response.
            const auto data = result.value("data").toObject();
            m_resultReference = data.value("reference").toString();
            if (m_resultReference.isEmpty()) m_resultReference = data.value("instanceReference").toString();
            m_resultId = m_operation == "account.login" ? data.value("internalId").toString()
                                                        : data.value("id").toString(data.value("instance").toString());
            m_resultRoot = data.value("root").toString(data.value("destination").toString());
            setProgress(1, 1);
            emitSucceeded();
        } else {
            QString reason = result.value("error").toString();
            for (const auto& item : result.value("data").toObject().value("items").toArray()) {
                if (reason.isEmpty() && !item.toObject().value("ok").toBool()) reason = item.toObject().value("error").toString();
            }
            emitFailed(reason.isEmpty() ? QObject::tr("操作未全部完成。") : reason);
        }
    }

   private:
    QString m_operation;
    QString m_resultReference, m_resultId, m_resultRoot, m_resultErrorCode;
    QJsonObject m_parameters;
    inline static QSet<QString> s_paths;
    std::unique_ptr<UserInteraction> m_interaction;
    Task::Ptr m_step;
    QJsonObject m_response;
    LauncherApi m_api;
    QPointer<Task> m_child;
    QPointer<QEventLoop> m_inputLoop;
    QJsonObject m_pendingInput;
    QJsonValue m_answer;
    bool m_cancelled = false;
    bool m_allowEmbeddedDownloadPage = false;
};

}  // namespace

AsyncTaskRuntime& AsyncTaskRuntime::instance()
{
    static AsyncTaskRuntime service;
    return service;
}

AsyncTaskRuntime::AsyncTaskRuntime(QObject* parent) : QObject(parent)
{
    loadJournal();
    m_tick = new QTimer(this);
    m_tick->setInterval(250);
    connect(m_tick, &QTimer::timeout, this, [this] {
        const auto ids = m_order;
        for (const auto& id : ids) {
            if (!m_records.contains(id)) continue;
            const auto& record = m_records.value(id);
            if (!record.finished && (record.state == "running" || record.state == "queued")) emitChanged(record);
        }
    });
    m_tick->start();
}

namespace {
// Only these operations bypass LauncherApi::execute. All other supported operations
// use one scoped interaction channel, even when they do not normally ask for input.
const QStringList nativeOperations{
    "instance.convert.import", "instance.convert.export", "instance.update", "java.install", "instance.component.set-version",
    "server.start", "instance.export", "account.login", "account.refresh", "resource.install"
};

bool nativeOperation(const QString& op, const QJsonObject& parameters)
{
    if (op != "account.login") return nativeOperations.contains(op);
    const auto type = parameters.value("type").toString().trimmed().toLower();
    return type == "microsoft" || type == "msa" || type == "microsoft-account" || type == "offline";
}

QString pathKey(const QString& path)
{
    const QFileInfo file(path.trimmed());
    auto key = file.canonicalFilePath();
    if (key.isEmpty()) {
        const auto parent = file.absoluteDir().canonicalPath();
        key = parent.isEmpty() ? file.absoluteFilePath() : QDir(parent).filePath(file.fileName());
    }
    return "path:" + QDir::cleanPath(key).toCaseFolded();
}
}  // namespace

const QStringList& AsyncTaskRuntime::operations()
{
    static const QStringList supported = [] {
        QStringList result = nativeOperations + QStringList{
        "instance.world.import", "instance.world.create", "instance.world.copy", "instance.world.copy-to",
        "instance.world.delete", "instance.world.rename", "instance.world.reset-icon",
        "instance.import", "instance.create", "instance.special-loader.install", "instance.launch", "modpack.install",
        "instance.managed-pack.update",
        "resource.install-version", "resource.install-with-dependencies", "instance-store.add", "instance-store.update",
        "instance-store.remove", "instance.store-transfer", "startup.set-data-location", "startup.migrate", "startup.dismiss-migration",
        "startup.complete", "vanilla.loader.install", "sync.profile.save", "sync.profile.remove", "sync.profile.plan",
        "sync.profile.apply", "vanilla-instance.provenance", "external-launchers.list-recognizers", "external-launchers.icon"
        };
        result.append("account.preset.test");
        for (const auto& route : LittleSkin::routes)
            result.append("account.littleskin." + route.name);
        return result;
    }();
    return supported;
}

void AsyncTaskRuntime::addResourceKeys(Record& record) const
{
    const auto& op = record.operation;
    auto& p = record.parameters;
    const auto write = [&](const QString& key) {
        if (record.conflictKey.isEmpty()) record.conflictKey = key;
        record.writes.insert(key);
    };
    // A migration or store reconfiguration can invalidate every loaded object.
    // Use a real reader/writer barrier instead of an unrelated "global" mutex.
    if (op.startsWith("startup.") || op.startsWith("instance-store.")) {
        write("data-root");
    } else {
        record.reads.insert("data-root");
    }
    if (!nativeOperation(op, p) && !parallelInstall(op, p))
        record.writes.insert("interactive-install"); // ScopedUserInteraction spans nested Qt event loops.

    if (op == "account.login") {
        write("accounts");
    } else if (op.startsWith("account.littleskin.") && op != "account.littleskin.announcements") {
        record.reads.insert("accounts");
        write("account:" + p.value("account").toString().toCaseFolded());
    } else if (op == "account.refresh") {
        record.reads.insert("accounts");
        const auto account = findAccount(p.value("account").toString());
        p.insert("account", account ? account->internalId() : QString());
        write("account:" + p.value("account").toString().toCaseFolded());
    } else if (op == "java.install") {
        write("java");
    } else if (op == "instance.create" || op == "instance.import" || op == "modpack.install") {
        record.reads.insert("instances");
        record.reads.insert("instance-tree");
    } else if (op.startsWith("instance.convert.") || op == "vanilla.loader.install") {
        // Arbitrary source/target directories can alias a loaded instance or its parent.
        write("instance-tree");
        if (op == "instance.convert.import") write("instances");
        write(pathKey(p.value("target").toString()));
    } else if (op.startsWith("sync.profile.")) {
        const auto profile = p.value("profile").toObject();
        write("sync:" + profile.value("id").toString(p.value("id").toString()).trimmed().toCaseFolded());
        if (op == "sync.profile.apply" || op == "sync.profile.plan") write("instance-tree");
        if (op != "sync.profile.remove") record.profileBindings = profileBindings(p);
        record.writes.insert("sync-profiles");
    } else if (op.startsWith("resource.") || op.startsWith("instance.") || op == "server.start") {
        record.reads.insert("instance-tree");
        record.requiresInstance = true;
        const bool cross = op == "instance.world.copy-to";
        if (cross) {
            auto* source = LauncherApiModel::InstanceObject::resolve(p.value("sourceInstance").toString()).get();
            if (source) {
                record.worldSource = source;
                record.sourceInstanceId = source->id();
                record.sourceInstanceReference = InstanceObject::referenceFor(source);
                p.insert("sourceInstance", record.sourceInstanceReference);
                record.reads.insert("instance:" + record.sourceInstanceReference.toCaseFolded());
            }
        }
        const auto reference = p.value(cross ? "targetInstance" : "instance").toString();
        auto* instance = LauncherApiModel::InstanceObject::resolve(reference).get();
        // Pin aliases at admission. A rename while queued must not retarget the lease.
        if (instance) {
            record.target = instance;
            record.instanceId = instance->id();
            record.instanceReference = InstanceObject::referenceFor(instance);
            p.insert(cross ? "targetInstance" : "instance", record.instanceReference);
        }
        const auto key = "instance:" + record.instanceReference.toCaseFolded();
        if (op.startsWith("resource.")) {
            // Downloads share the instance lease but exclude exports and bulk edits.
            record.reads.insert(key);
            if (catalogDownload(op, p)) {
                record.reads.insert(key + ":resources");
                if (p.value("kind").toString() == "worlds") write(key + ":saves");
                if (p.value("kind").toString() == "datapacks") record.reads.insert(key + ":saves");
                write(key + ":project:" + p.value("provider").toString() + ":" + p.value("projectId").toString());
            } else {
                write(key + ":resources");
            }
        } else if (op == "instance.export") {
            record.reads.insert(key);
            write(key + ":resources");
            write(pathKey(p.value("output").toString()));
        } else {
            write(key);
            if (op == "instance.store-transfer") {
                write("instances");
                write("store:" + p.value("targetStoreId").toString());
            }
            if (op == "instance.launch") {
                write("accounts");
                write("java");
            }
            if (op == "instance.update") {
                record.reads.insert("sync-profiles");
                auto* list = APPLICATION->instances();
                for (int i = 0; i < list->count(); ++i) {
                    auto* endpoint = list->at(i);
                    record.legacyEndpoints.insert(endpoint->id(), endpoint);
                }
            }
        }
    }
}

int AsyncTaskRuntime::deadlineFor(const QString& operation) const
{
    if (operation == "modpack.install") return 30 * 60 * 1000;
    if (operation == "instance.create" || operation == "instance.import" || operation == "instance.convert.import" || operation == "instance.convert.export") return 30 * 60 * 1000;
    if (operation == "resource.install" || operation == "resource.install-version") return 15 * 60 * 1000;
    if (operation == "instance.component.set-version") return 10 * 60 * 1000;
    if (operation == "instance.special-loader.install") return 30 * 60 * 1000;
    if (operation == "java.install") return 15 * 60 * 1000;
    if (operation == "resource.install-with-dependencies") return 20 * 60 * 1000;
    if (operation == "account.refresh") return 5 * 60 * 1000;
    // Device-code authentication can legitimately wait for an arbitrary
    // amount of time.  Do not impose a hidden ten-minute cancellation on the
    // normal login path; callers that need a deadline can opt in explicitly
    // through `timeoutMs` in the task parameters.
    if (operation == "account.login") return 0;
    if (operation == "instance.launch") return 10 * 60 * 1000;
    if (operation == "instance.export") return 30 * 60 * 1000;
    if (operation == "server.start") return 5 * 60 * 1000;
    if (operation == "instance.managed-pack.update") return 30 * 60 * 1000;
    if (operation == "instance.update") return 20 * 60 * 1000;
    if (operation == "startup.migrate") return 0;
    if (operation == "startup.set-data-location") return 30 * 60 * 1000;
    if (operation == "instance.store-transfer" || operation == "vanilla.loader.install" || operation == "sync.profile.apply") return 30 * 60 * 1000;
    return 15 * 60 * 1000;
}

QJsonObject AsyncTaskRuntime::start(const QString& operation, const QJsonObject& parameters, UserInteraction& interaction, const QString& sessionId)
{
    if (sessionId.isEmpty()) return ApiResult::failure("An active task session is required.", 2);
    if (!operations().contains(operation))
        return { { "ok", false }, { "error", QStringLiteral("Unsupported async task operation: %1").arg(operation) } };

    const auto idempotencyKey = parameters.value("idempotencyKey").toString();
    if (!idempotencyKey.isEmpty()) {
        for (const auto& id : m_order) {
            const auto& old = m_records.value(id);
            if (old.owner != sessionId || old.idempotencyKey != idempotencyKey) continue;
            if (old.operation != operation)
                return { { "ok", false }, { "error", tr("This idempotency key is already used by another operation.") } };
            return { { "ok", true }, { "data", snapshot(old, sessionId) }, { "deduplicated", true } };
        }
    }

    pruneRecords();
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    Record record;
    record.id = id;
    record.owner = sessionId;
    record.operation = operation;
    record.parameters = parameters;
    record.idempotencyKey = idempotencyKey;
    record.allowEmbeddedDownloadPage = interaction.supportsEmbeddedDownloadPage();
    record.priority = parameters.value("priority").toString() == "high" ? 1 : 0;
    record.queuedAt = QDateTime::currentMSecsSinceEpoch();
    record.deadlineMs = deadlineFor(operation);
    if (operation == "account.login") {
        const auto requestedTimeout = parameters.value("timeoutMs").toInt();
        if (requestedTimeout > 0) record.deadlineMs = qBound(1000, requestedTimeout, 24 * 60 * 60 * 1000);
    }
    addResourceKeys(record);
    if (catalogDownload(operation, record.parameters) && idempotencyKey.isEmpty()) {
        for (const auto& old : std::as_const(m_records)) {
            if (!old.finished && old.owner == sessionId && old.operation == operation && old.parameters == record.parameters)
                return { { "ok", true }, { "data", snapshot(old, sessionId) }, { "deduplicated", true } };
        }
    }
    // Fail before journaling; begin() checks again at dispatch if store policy changed.
    if (record.target) {
        const auto denied = InstanceCollaboration::requireWritable(record.target.data(), operation, record.parameters);
        if (!denied.isEmpty()) return denied;
    }
    m_records.insert(id, record);
    m_order.append(id);
    m_pending.append(id);
    saveJournal();
    emitChanged(m_records[id]);
    pump();
    return status(id, sessionId);
}

bool AsyncTaskRuntime::canAcquire(const Record& record) const
{
    for (const auto& key : record.reads)
        if (m_writers.contains(key)) return false;
    for (const auto& key : record.writes) {
        if (m_writers.contains(key)) return false;
        if (m_readerCounts.value(key) > 0) return false;
    }
    return true;
}

void AsyncTaskRuntime::acquire(const Record& record)
{
    for (const auto& key : record.reads) m_readerCounts[key] += 1;
    for (const auto& key : record.writes) m_writers.insert(key);
}

void AsyncTaskRuntime::release(const Record& record)
{
    for (const auto& key : record.reads) {
        const auto count = m_readerCounts.value(key) - 1;
        if (count <= 0) m_readerCounts.remove(key);
        else m_readerCounts[key] = count;
    }
    for (const auto& key : record.writes) m_writers.remove(key);
}

void AsyncTaskRuntime::pump()
{
    if (m_pumping) return;
    QScopedValueRollback<bool> pumping(m_pumping, true);
    while (m_active < maxActive && !m_pending.isEmpty()) {
        int best = -1;
        qint64 bestScore = std::numeric_limits<qint64>::min();
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (int i = 0; i < m_pending.size(); ++i) {
            const auto& candidate = m_records[m_pending.at(i)];
            if (candidate.finished || !canAcquire(candidate)) continue;
            const qint64 age = now - candidate.queuedAt;
            const qint64 score = static_cast<qint64>(candidate.priority) * 1000000000LL + age;
            if (score > bestScore) { best = i; bestScore = score; }
        }
        if (best < 0) break;
        const auto id = m_pending.takeAt(best);
        auto& record = m_records[id];
        if (record.finished) continue;
        acquire(record);
        record.state = "running";
        record.startedAt = now;
        ++m_active;
        armDeadline(record.id);
        saveJournal();
        emitChanged(record);
        // Start on the next event-loop turn. Most task implementations return
        // immediately from start(), but provider-backed operations adapt the
        // synchronous compatibility API with a nested event loop. Deferring
        // the call lets neo.task.start return its task id first, so status,
        // progress and cancellation requests can be processed while that
        // provider task is running.
        QTimer::singleShot(0, this, [this, id] { dispatch(id); });
    }
}

void AsyncTaskRuntime::dispatch(const QString& id)
{
    // Never retain a reference into QHash across signals or a nested event loop.
    const auto record = m_records.value(id);
    if (record.finished || record.state != "running") return;
    if (record.owner.isEmpty() || record.stopReason != StopReason::NotRequested) {
        finish(id, false, "cancelled");
        return;
    }
    // Install tasks rebind their own channel in asynchronous callbacks. Legacy
    // adapters still rely on the surrounding synchronous interaction scope.
    if (!nativeOperation(record.operation, record.parameters) && activeUserInteraction &&
        !parallelInstall(record.operation, record.parameters)) {
        QTimer::singleShot(50, this, [this, id] { dispatch(id); });
        return;
    }
    m_records[id].dispatching = true;
    if (!record.profileBindings.isEmpty() && record.profileBindings != profileBindings(record.parameters)) {
        finish(id, false, "Sync profile endpoints changed while queued.");
        return;
    }
    if (record.operation == "instance.world.copy-to" && !stillBound(record.worldSource, record.sourceInstanceReference)) {
        finish(id, false, "Source instance not found.");
        return;
    }
    if (record.requiresInstance && !stillBound(record.target, record.instanceReference)) {
        finish(id, false, "Instance not found.");
        return;
    }
    if (nativeOperation(record.operation, record.parameters)) {
        QString token;
        const auto denied = InstanceCollaboration::instance().begin(record.owner, record.operation, record.parameters, token);
        if (!denied.isEmpty()) {
            m_records[id].errorCode = denied.value("errorCode").toString();
            finish(id, false, denied.value("error").toString(tr("Operation rejected by shared write protection.")));
            return;
        }
        m_records[id].writeToken = token;
        if (m_records[id].stopReason != StopReason::NotRequested) {
            finish(id, false, "cancelled");
            return;
        }
    }
    startRecord(record);
    if (auto it = m_records.find(id); it != m_records.end()) it->dispatching = false;
}

void AsyncTaskRuntime::armDeadline(const QString& id)
{
    auto& record = m_records[id];
    if (record.deadlineMs <= 0) return;
    record.deadline = new QTimer(this);
    record.deadline->setSingleShot(true);
    connect(record.deadline, &QTimer::timeout, this, [this, id] { stop(id, StopReason::Deadline); });
    record.deadline->start(record.deadlineMs);
}

void AsyncTaskRuntime::finish(const QString& taskId, bool success, const QString& error, const QString& instanceId)
{
    if (!m_records.contains(taskId) || m_records[taskId].finished || m_records[taskId].finishing) return;
    m_records[taskId].finishing = true;
    const auto current = m_records.value(taskId);
    const bool completed = success && current.stopReason == StopReason::NotRequested;
    if (!current.writeToken.isEmpty()) InstanceCollaboration::instance().end(current.writeToken, completed);
    // The update and its optional follow-up are separate writes. Keep the
    // runtime leases until both have settled, but do not nest shared tokens.
    const auto synced = completed && current.operation == "instance.update"
        ? autoSyncAfterUpdate(current.target, current.instanceReference, m_records.value(taskId).owner,
                              current.legacyEndpoints, m_readerCounts, m_writers) : 0;

    auto& record = m_records[taskId];
    record.writeToken.clear();
    record.finished = true;
    if (record.stopReason == StopReason::Deadline) {
        record.state = "failed";
        record.status = record.error = QStringLiteral("任务超时");
    } else if (record.stopReason == StopReason::User) {
        record.state = record.error = "cancelled";
        record.status = tr("已取消");
    } else {
        record.state = success ? "succeeded" : "failed";
        record.error = error;
        if (synced > 0) record.status = QObject::tr("Updated; synchronized %1 profile(s)").arg(synced);
    }
    record.finishedAt = QDateTime::currentMSecsSinceEpoch();
    if (stillBound(current.target, current.instanceReference)) record.instanceId = current.target->id();
    else if (record.instanceId.isEmpty()) record.instanceId = instanceId;
    if (record.deadline) {
        record.deadline->stop();
        record.deadline->deleteLater();
        record.deadline = nullptr;
    }
    if (record.task) {
        // Drop task-owned adapters, child credentials and shared-pointer signal cycles.
        disconnect(record.task.get(), nullptr, this, nullptr);
        record.task.reset();
    }
    record.deviceCode.clear();
    record.deviceUrl.clear();
    record.deviceExpiresIn = 0;
    record.parameters = { { "name", record.parameters.value("name") } };
    record.instancesBefore.clear();
    record.legacyEndpoints.clear();
    record.profileBindings.clear();
    record.target.clear();
    record.worldSource.clear();
    if (current.state == "running") {
        release(record);
        --m_active;
    } else {
        m_pending.removeAll(taskId);
    }
    saveJournal();
    emitChanged(record);
    pump();
}

void AsyncTaskRuntime::emitChanged(const Record& record)
{
    // Every connected MCP client and subscription receives this signal.
    emit taskChanged(snapshot(record));
}

QJsonObject AsyncTaskRuntime::snapshot(const Record& record, const QString& sessionId) const
{
    // Allow-list shared data: even status/error, child labels and lease keys can
    // contain private URLs, paths or values supplied by an authentication provider.
    QJsonObject result{
        { "taskId", record.id }, { "operation", record.operation }, { "state", record.state },
        { "progress", static_cast<double>(record.progress) }, { "total", static_cast<double>(record.total) },
        { "totalProgress", static_cast<double>(record.total) },
        { "transferRate", record.task ? static_cast<double>(record.task->getTransferRate()) : 0.0 },
        { "finished", record.finished }, { "cancelRequested", record.stopReason == StopReason::User },
        { "createdAt", static_cast<double>(record.queuedAt) }, { "startedAt", static_cast<double>(record.startedAt) },
        { "finishedAt", static_cast<double>(record.finishedAt) }, { "instanceId", record.instanceId },
        { "instanceReference", record.instanceReference },
        { "sourceInstanceId", record.sourceInstanceId }, { "sourceInstanceReference", record.sourceInstanceReference },
        { "createdInstanceId", record.createdInstanceId }, { "createdInstanceReference", record.createdInstanceReference },
        { "pid", static_cast<double>(record.pid) }
    };
    if (sessionId.isEmpty() || sessionId != record.owner) return result;
    if (!record.loginAccountId.isEmpty()) result.insert("loginAccountId", record.loginAccountId);
    const auto progress = record.task ? TaskProgressSnapshot::snapshot(record.task.get(), 96, APPLICATION_DYN && APPLICATION->settings()->get("ShowDownloadEngine").toBool()) : QJsonObject{};
    const auto* adapter = dynamic_cast<ApiOperationTask*>(record.task.get());
    const bool interactive = !record.finished && record.stopReason == StopReason::NotRequested;
    if (interactive && adapter && adapter->skippableDownload()) result.insert("canSkipGameFiles", true);
    result.insert("status", record.status);
    result.insert("error", record.error);
    if (!record.warnings.isEmpty()) result.insert("warnings", record.warnings);
    if (!record.errorCode.isEmpty()) result.insert("errorCode", record.errorCode);
    result.insert("name", record.parameters.value("name").toString());
    result.insert("details", record.task ? record.task->getDetails() : QString());
    result.insert("interaction", interactive && adapter ? adapter->pendingInteraction() : QJsonObject{});
    result.insert("children", progress.value("children").toArray());
    result.insert("steps", result.value("children"));
    result.insert("summary", progress.value("summary"));
    result.insert("childrenTruncated", progress.value("childrenTruncated"));
    result.insert("conflictKey", record.conflictKey);
    result.insert("reads", QJsonArray::fromStringList(QStringList(record.reads.begin(), record.reads.end())));
    result.insert("writes", QJsonArray::fromStringList(QStringList(record.writes.begin(), record.writes.end())));
    result.insert("deviceCode", interactive ? (adapter ? adapter->deviceCode : record.deviceCode) : QString());
    result.insert("deviceUrl", interactive ? (adapter ? adapter->deviceUrl : record.deviceUrl) : QString());
    result.insert("deviceExpiresIn", interactive ? (adapter ? adapter->deviceExpiresIn : record.deviceExpiresIn) : 0);
    result.insert("idempotencyKey", record.idempotencyKey);
    return result;
}

QJsonObject AsyncTaskRuntime::status(const QString& taskId, const QString& sessionId) const
{
    if (!m_records.contains(taskId)) return { { "ok", false }, { "error", "Unknown async task." } };
    return { { "ok", true }, { "data", snapshot(m_records.value(taskId), sessionId) } };
}

QJsonArray AsyncTaskRuntime::snapshots(const QString& sessionId) const
{
    QJsonArray tasks;
    for (auto it = m_order.crbegin(); it != m_order.crend(); ++it)
        tasks.append(snapshot(m_records.value(*it), sessionId));
    return tasks;
}

QJsonObject AsyncTaskRuntime::list(const QString& sessionId) const
{
    return { { "ok", true }, { "data", QJsonObject{ { "tasks", snapshots(sessionId) } } } };
}

QJsonObject AsyncTaskRuntime::respond(const QJsonObject& parameters, const QString& sessionId)
{
    const auto id = parameters.value("taskId").toString();
    const auto record = m_records.value(id);
    if (sessionId.isEmpty() || sessionId != record.owner) return ApiResult::failure("Task is not owned by this session.", 2);
    auto* task = dynamic_cast<ApiOperationTask*>(record.task.get());
    if (!task || record.finishing || record.stopReason != StopReason::NotRequested)
        return ApiResult::failure("Task is not awaiting input.");
    return task->respond(parameters);
}

QJsonObject AsyncTaskRuntime::cancel(const QString& taskId, const QString& sessionId, bool skipGameFiles)
{
    if (sessionId.isEmpty() || sessionId != m_records.value(taskId).owner)
        return ApiResult::failure("Task is not owned by this session.", 2);
    const auto task = m_records.value(taskId).task;
    const auto* adapter = dynamic_cast<ApiOperationTask*>(task.get());
    auto* download = adapter ? adapter->skippableDownload() : nullptr;
    if (skipGameFiles) {
        // Classic's Skip stops only the optional downloads. The pack still commits.
        if (!download || !download->abort()) return ApiResult::failure(tr("No optional download to skip."));
        return status(taskId, sessionId);
    }
    if (download) return ApiResult::failure(tr("Only optional game downloads can be skipped at this stage."));
    return stop(taskId, StopReason::User, sessionId);
}

void AsyncTaskRuntime::disconnectSession(const QString& sessionId)
{
    if (sessionId.isEmpty()) return;
    // Revoke every capability before abort() can synchronously publish or pump.
    QStringList active;
    for (auto& record : m_records) {
        if (record.owner != sessionId) continue;
        record.owner.clear();
        record.status.clear();
        record.error.clear();
        record.idempotencyKey.clear();
        record.deviceCode.clear();
        record.deviceUrl.clear();
        record.deviceExpiresIn = 0;
        if (!record.finished) active.append(record.id);
    }
    {
        QScopedValueRollback<bool> pause(m_pumping, true);
        for (const auto& id : active) stop(id, StopReason::User);
    }
    pump();
}

QJsonObject AsyncTaskRuntime::stop(const QString& taskId, StopReason reason, const QString& viewer)
{
    if (!m_records.contains(taskId)) return { { "ok", false }, { "error", "Unknown async task." } };
    auto& record = m_records[taskId];
    if (record.finished || record.finishing || record.stopReason != StopReason::NotRequested) return status(taskId, viewer);
    if (record.operation == "startup.migrate" && record.task)
        return ApiResult::failure(tr("Migration must finish copying before another operation can start."));
    record.stopReason = reason;
    if (record.deadline) record.deadline->stop();
    const auto task = record.task;
    if (!task && !record.dispatching) {
        finish(taskId, false);
    } else {
        // Keep every lease through abort, including asynchronous worker cleanup
        // and unwinding of an adapter's nested exec(). Only finished releases it.
        record.status = reason == StopReason::Deadline ? tr("任务超时，正在清理临时文件") : tr("正在取消并清理临时文件");
        if (task && task->isRunning()) task->abort();
        if (const auto it = m_records.constFind(taskId); it != m_records.cend() && !it->finished) emitChanged(*it);
    }
    return status(taskId, viewer);
}

void AsyncTaskRuntime::watchTask(const QString& id, const Task::Ptr& task, const QString& status)
{
    auto& record = m_records[id];
    if (record.task) disconnect(record.task.get(), nullptr, this, nullptr);
    record.task = task;
    // Model setup can emit signals synchronously before the worker is attached.
    // Let start() initialize the worker before forwarding a pending stop.
    if (record.stopReason != StopReason::NotRequested) {
        QTimer::singleShot(0, this, [this, id] {
            const auto active = m_records.value(id).task;
            if (active && active->isRunning()) active->abort();
        });
    }
    if (!status.isEmpty()) record.status = status;
    connect(task.get(), &Task::status, this, [this, id](const QString& value) {
        auto it = m_records.find(id);
        if (it != m_records.end() && !it->finished && it->stopReason == StopReason::NotRequested) it->status = value;
    });
    connect(task.get(), &Task::progress, this, [this, id](qint64 current, qint64 total) {
        auto it = m_records.find(id);
        if (it == m_records.end() || it->finished) return;
        it->progress = current;
        it->total = total;
    });
}

void AsyncTaskRuntime::startRecord(const Record& record)
{
    const auto id = record.id;
    if (record.operation == "instance.convert.import" || record.operation == "instance.convert.export") {
        const auto mode = record.operation == "instance.convert.import" ? VanillaConversionTask::Mode::Import : VanillaConversionTask::Mode::Export;
        auto task = makeShared<VanillaConversionTask>(mode, record.parameters);
        watchTask(id, task, record.operation == "instance.convert.import" ? QStringLiteral("准备导入") : QStringLiteral("准备导出"));
        connect(task.get(), &Task::details, this, [this, id](const QString& details) {
            if (m_records.contains(id) && !m_records[id].finished) {
                m_records[id].status = details;
                emitChanged(m_records[id]);
            }
        });
        connect(task.get(), &Task::finished, this, [this, id, task]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            const bool successful = task->wasSuccessful();
            const auto destination = task->report().destination;
            const auto group = m_records[id].parameters.value("group").toString();
            if (successful && !destination.isEmpty() && m_records[id].operation == QStringLiteral("instance.convert.import")) {
                APPLICATION->instances()->loadList();
                for (int i = 0; i < APPLICATION->instances()->count(); ++i) {
                    auto* instance = APPLICATION->instances()->at(i);
                    if (QDir::cleanPath(instance->instanceRoot()) == QDir::cleanPath(destination)) {
                        m_records[id].createdInstanceId = instance->id();
                        m_records[id].createdInstanceReference = InstanceObject::referenceFor(instance);
                        if (!group.isEmpty()) APPLICATION->instances()->setInstanceGroup(instance->id(), group);
                        break;
                    }
                }
            }
            finish(id, successful, successful ? QString() : task->failReason());
        });
        task->start();
        return;
    }
    if (record.operation == "instance.update") {
        auto* instance = record.target.data();
        if (!instance) { finish(id, false, "Instance not found."); return; }
        if (instance->isRunning()) { finish(id, false, "A running instance cannot be updated."); return; }
        const auto updateTasks = instance->createUpdateTask();
        if (updateTasks.isEmpty()) { finish(id, true, {}, instance->id()); return; }
        auto task = makeShared<SequentialTask>(QObject::tr("Update instance %1").arg(instance->name()));
        for (const auto& updateTask : updateTasks) task->addTask(updateTask);
        watchTask(id, task, "正在更新实例");
        connect(task.get(), &Task::finished, this, [this, id, task, instanceId = instance->id()]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            finish(id, task->wasSuccessful(), task->wasSuccessful() ? QString() : task->failReason(), instanceId);
        });
        task->start();
        return;
    }

    if (record.operation == "java.install") {
        const auto parameters = record.parameters;
        const auto metadata = parameters.value("metadata").toObject();
        const auto url = QUrl(parameters.value("url").toString(metadata.value("url").toString()));
        const auto name = parameters.value("name").toString(metadata.value("name").toString());
        const auto type = parameters.value("downloadType").toString(metadata.value("downloadType").toString());
        const auto checksumType = parameters.value("checksumType").toString(metadata.value("checksumType").toString());
        const auto checksumHash = parameters.value("checksumHash").toString(metadata.value("checksumHash").toString());
        if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https")) { finish(id, false, "Java installation requires an HTTP(S) URL."); return; }
        if (name.isEmpty() || name == "." || name == ".." || QDir::isAbsolutePath(name) || name.contains('/') || name.contains('\\') || name.contains("..")) { finish(id, false, "Java installation name is invalid."); return; }
        const auto root = APPLICATION->javaPath().trimmed();
        if (root.isEmpty()) { finish(id, false, "The managed Java directory is not configured."); return; }
        const auto finalPath = QDir(root).filePath(name);
        if (QFileInfo::exists(finalPath)) {
            if (!parameters.value("replace").toBool()) { finish(id, false, "Java installation already exists: " + name); return; }
            if (!FS::deletePath(finalPath)) { finish(id, false, "Could not replace existing Java installation: " + name); return; }
        }
        Task::Ptr task;
        if (type.compare("manifest", Qt::CaseInsensitive) == 0)
            task = makeShared<Java::ManifestDownloadTask>(url, finalPath, checksumType, checksumHash);
        else if (type.compare("archive", Qt::CaseInsensitive) == 0)
            task = makeShared<Java::ArchiveDownloadTask>(url, finalPath, checksumType, checksumHash);
        else { finish(id, false, "Unsupported Java download type: " + type); return; }
        watchTask(id, task, "正在下载 Java 运行时");
        connect(task.get(), &Task::finished, this, [this, id, task, finalPath]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            if (!task->wasSuccessful()) {
                FS::deletePath(finalPath);
                finish(id, false, task->failReason());
            } else {
                finish(id, true);
            }
        });
        task->start();
        return;
    }

    if (record.operation == "instance.component.set-version") {
        const auto parameters = record.parameters;
        const auto instance = dynamic_cast<MinecraftInstance*>(record.target.data());
        if (!instance) { finish(id, false, "Minecraft instance not found."); return; }
        if (instance->traits().contains(QStringLiteral("vanilla-compatible"))) {
            finish(id, false, "This external vanilla instance must be converted to a Prism copy before changing components.");
            return;
        }
        if (instance->isRunning()) { finish(id, false, "Components cannot be modified while the instance is running."); return; }
        const auto requestedUid = parameters.value("component").toString().trimmed();
        const auto version = parameters.value("version").toString().trimmed();
        if (requestedUid.isEmpty() || version.isEmpty()) { finish(id, false, "A component id and version are required."); return; }
        const auto uid = loaderUid(requestedUid);
        auto profile = instance->getPackProfile();
        if (!profile->isLoaded()) {
            const auto loaded = profile->reload(Net::Mode::Offline);
            if (!loaded) { finish(id, false, loaded.error); return; }
        }

        // Match VersionPage: Minecraft is the important root component and a
        // version switch clears an instance-specific Java override when the
        // automatic Java switch settings are enabled.
        auto important = parameters.value("important").toBool(false);
        if (uid == "net.minecraft") {
            important = true;
            if (APPLICATION->settings()->get("AutomaticJavaSwitch").toBool() && instance->settings()->get("AutomaticJava").toBool() &&
                instance->settings()->get("OverrideJavaLocation").toBool()) {
                instance->settings()->set("OverrideJavaLocation", false);
                instance->settings()->set("JavaPath", "");
            }
        }

        // Cleanroom updates replace the instance package and patch files. A
        // plain PackProfile version edit leaves the old package in place, so
        // use the same dedicated task as the legacy VersionPage.
        if (Meta::Cleanroom::isUid(uid)) {
            profile->saveNow();
            const auto packageTask = Meta::Cleanroom::updateInstanceTask(instance->componentRoot(), uid, version);
            if (!packageTask) { finish(id, false, "The loader package update task could not be created."); return; }
            watchTask(id, packageTask, "正在更新 " + Meta::Cleanroom::name(uid) + " " + version);
            connect(packageTask.get(), &Task::finished, this, [this, id, uid, profile, packageTask, instanceId = instance->id()]() {
                if (!m_records.contains(id) || m_records[id].finished) return;
                if (!stillBound(m_records[id].target, m_records[id].instanceReference)) {
                    finish(id, false, "Instance changed during component update.");
                    return;
                }
                if (m_records[id].stopReason != StopReason::NotRequested || !packageTask->wasSuccessful()) {
                    finish(id, false, packageTask->failReason(), instanceId);
                    return;
                }
                const auto reloaded = profile->reload(Net::Mode::Online);
                if (!reloaded) {
                    finish(id, false, reloaded.error, instanceId);
                    return;
                }
                const auto resolveTask = profile->getCurrentTask();
                if (!resolveTask) {
                    profile->saveNow();
                    finish(id, true, {}, instanceId);
                    return;
                }
                watchTask(id, resolveTask, "正在解析 " + Meta::Cleanroom::name(uid) + " 组件依赖");
                connect(resolveTask.get(), &Task::finished, this, [this, id, profile, resolveTask, instanceId]() {
                    if (!m_records.contains(id) || m_records[id].finished) return;
                    if (!stillBound(m_records[id].target, m_records[id].instanceReference)) {
                        finish(id, false, "Instance changed during component update.");
                        return;
                    }
                    const bool success = resolveTask->wasSuccessful();
                    if (success) profile->saveNow();
                    finish(id, success, success ? QString() : resolveTask->failReason(), instanceId);
                });
            });
            packageTask->start();
            return;
        }

        if (!profile->selectComponentVersion(uid, version, important)) {
            finish(id, false, "The component version could not be changed.");
            return;
        }
        profile->resolve(Net::Mode::Online);
        const auto task = profile->getCurrentTask();
        if (!task) {
            profile->saveNow();
            finish(id, true, {}, instance->id());
            return;
        }
        watchTask(id, task, "正在解析组件依赖");
        connect(task.get(), &Task::finished, this, [this, id, profile, task, instanceId = instance->id()]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            if (!stillBound(m_records[id].target, m_records[id].instanceReference)) {
                finish(id, false, "Instance changed during component update.");
                return;
            }
            const bool success = task->wasSuccessful();
            if (success) profile->saveNow();
            finish(id, success, success ? QString() : task->failReason(), instanceId);
        });
        // PackProfile::resolve already started this task.
        return;
    }

    if (!nativeOperation(record.operation, record.parameters)) {
        QJsonObject parameters;
        if (record.operation == "modpack.install") {
            for (const auto key : { "provider", "projectId", "versionId", "name", "group", "icon", "optionalMods", "privateCode", "offline", "targetStoreId", "copyTemplateDir", "downloadGameFiles" })
                if (record.parameters.contains(key)) parameters.insert(key, record.parameters.value(key));
        } else if (record.operation == "resource.install-version") {
            for (const auto key : { "provider", "kind", "projectId", "versionId", "instance", "world", "replace", "minecraftVersion", "loaders", "pluginLoaders", "includeChangelog" })
                if (record.parameters.contains(key)) parameters.insert(key, record.parameters.value(key));
        } else if (record.operation == "instance.import") {
            for (const auto key : { "source", "name", "group", "icon", "optionalMods", "targetStoreId", "targetFormat", "copyTemplateDir", "downloadGameFiles" })
                if (record.parameters.contains(key)) parameters.insert(key, record.parameters.value(key));
        } else if (record.operation == "instance.special-loader.install") {
            for (const auto key : { "instance", "loader", "minecraftVersion", "loaderVersion", "commitRef" })
                if (record.parameters.contains(key)) parameters.insert(key, record.parameters.value(key));
        } else {
            parameters = record.parameters;
        }
        // Snapshot at execution, not submission: another queued import may have
        // completed while this task waited for the instance-list lease.
        const bool producesInstance = record.operation == "instance.import" || record.operation == "instance.create" ||
                                      record.operation == "modpack.install" || record.operation == "instance.store-transfer";
        if (producesInstance) {
            for (int i = 0; i < APPLICATION->instances()->count(); ++i)
                m_records[id].instancesBefore.insert(InstanceObject::referenceFor(APPLICATION->instances()->at(i)));
        }
        auto task = makeShared<ApiOperationTask>(record.operation, parameters, record.allowEmbeddedDownloadPage, record.owner);
        if (m_records[id].stopReason != StopReason::NotRequested) { finish(id, false); return; }
        watchTask(id, task);
        connect(task.get(), &Task::aborted, this, [this, id] {
            auto it = m_records.find(id);
            if (it != m_records.end() && !it->finished && it->stopReason == StopReason::NotRequested)
                it->stopReason = StopReason::User;
        });
        connect(task.get(), &Task::finished, this, [this, id, task, producesInstance, instanceId = record.instanceId]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            const bool success = task->wasSuccessful();
            if (!success) m_records[id].errorCode = task->resultErrorCode();
            if (success && m_records[id].operation == "instance.managed-pack.update")
                m_records[id].warnings = task->resultWarnings();
            if (success && m_records[id].operation == "account.login") m_records[id].loginAccountId = task->resultId();
            if (success && producesInstance) {
                auto* list = APPLICATION->instances();
                list->saveNow();
                auto& result = m_records[id];
                if (!task->resultReference().isEmpty()) {
                    // The operation knows what it committed. Never substitute another
                    // new instance if its result has already disappeared from the list.
                    result.createdInstanceReference = task->resultReference();
                    result.createdInstanceId = task->resultId();
                    if (result.createdInstanceId.isEmpty()) {
                        if (auto* model = list->getInstanceByIdOrUuid(result.createdInstanceReference))
                            result.createdInstanceId = model->id();
                    }
                } else {
                    // Older handlers may only report a destination or a legacy ID.
                    // A move preserves the source UUID and is not a set addition.
                    const bool move = result.operation == "instance.store-transfer" &&
                                      result.parameters.value("mode").toString().compare("move", Qt::CaseInsensitive) == 0;
                    const auto root = task->resultRoot();
                    BaseInstance* created = nullptr;
                    for (int i = 0; i < list->count(); ++i) {
                        auto* candidate = list->at(i);
                        const auto reference = InstanceObject::referenceFor(candidate);
                        if (move && InstanceList::hasUuidPrefix(result.instanceReference)) {
                            if (reference != result.instanceReference) continue;
                        } else if (result.instancesBefore.contains(reference)) continue;
                        if (!task->resultId().isEmpty() && task->resultId() != candidate->id()) continue;
                        if (!root.isEmpty() && QFileInfo(root) != QFileInfo(candidate->instanceRoot())) continue;
                        if (created) { created = nullptr; break; }
                        created = candidate;
                    }
                    if (created) {
                        result.createdInstanceId = created->id();
                        result.createdInstanceReference = InstanceObject::referenceFor(created);
                    }
                }
            }
            finish(id, success, success ? QString() : task->failReason(), instanceId);
        });
        task->start();
        return;
    }

    if (record.operation == "server.start") {
        auto server = dynamic_cast<ServerInstance*>(record.target.data());
        if (!server) { finish(id, false, "Server instance not found."); return; }
        if (!server->isRunning() && !server->startServer()) { finish(id, false, "The server could not be started."); return; }
        finish(id, true, {}, server->id());
        return;
    }

    if (record.operation == "instance.export") {
        auto* instance = record.target.data();
        if (!instance) { finish(id, false, "Instance not found."); return; }
        auto task = makeShared<InstanceExportTask>(instance, record.parameters);
        watchTask(id, task, "正在导出实例");
        connect(task.get(), &Task::finished, this, [this, id, task, instanceId = instance->id()]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            // InstanceExportTask::abort can finish the wrapper before its archive worker.
            const auto children = task->getSubTasks();
            if (!children.isEmpty() && children.first()->isRunning()) {
                connect(children.first(), &Task::finished, this, [this, id] { finish(id, false); }, Qt::SingleShotConnection);
                return;
            }
            finish(id, task->wasSuccessful(), task->wasSuccessful() ? QString() : task->failReason(), instanceId);
        });
        task->start();
        return;
    }

    if (record.operation == "account.login") {
        const auto parameters = record.parameters;
        auto type = parameters.value("type").toString().trimmed().toLower();
        if (type == "msa" || type == "microsoft-account") type = "microsoft";
        const auto username = parameters.value("username").toString().trimmed();
        auto* accounts = APPLICATION->accounts();
        if (type == "offline") {
            QString error;
            const auto uuidMode = parameters.value("offlineUuidMode").toString("default").trimmed().toLower();
            auto account = accounts->createOfflineAccount(username, uuidMode, parameters.value("offlineUuid").toString(), error);
            if (!account) {
                finish(id, false, error);
                return;
            }
            accounts->addAccount(account);
            if (!accounts->defaultAccount()) accounts->setDefaultAccount(account);
            accounts->saveList();
            m_records[id].loginAccountId = account->internalId();
            finish(id, true);
            return;
        }
        MinecraftAccountPtr account;
        bool useDeviceCode = parameters.value("useDeviceCode").toBool(true);
        if (type == "microsoft") {
            account = MinecraftAccount::createBlankMSA();
        } else {
            finish(id, false, "Unsupported account type: " + type);
            return;
        }
        auto task = account->login(useDeviceCode);
        if (!task) { finish(id, false, "Could not start the Microsoft login flow."); return; }
        watchTask(id, task, "正在等待 Microsoft 登录");
        connect(task.get(), &AuthFlow::authorizeWithBrowserWithExtra, this,
                [this, id](const QString& url, const QString& code, int expiresIn) {
                    if (!m_records.contains(id) || m_records[id].finished) return;
                    auto& record = m_records[id];
                    record.deviceUrl = url;
                    record.deviceCode = code;
                    record.deviceExpiresIn = expiresIn;
                    record.status = "请在浏览器中完成 Microsoft 登录";
                    emitChanged(record);
                });
        connect(task.get(), &AuthFlow::authorizeWithBrowser, this,
                [this, id, useDeviceCode](const QUrl& url) {
                    if (!m_records.contains(id) || m_records[id].finished) return;
                    auto& record = m_records[id];
                    record.deviceUrl = url.toString();
                    record.deviceExpiresIn = 0;
                    record.status = useDeviceCode ? "请在浏览器中完成 Microsoft 登录" : "正在浏览器中完成 Microsoft 授权";
                    emitChanged(record);
                    if (!useDeviceCode && m_records.contains(id) && !m_records[id].finished && !m_records[id].owner.isEmpty())
                        DesktopServices::openUrl(url);
                });
        connect(task.get(), &Task::finished, this, [this, id, account, task]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            if (!task->wasSuccessful()) { finish(id, false, task->failReason()); return; }
            if (m_records[id].stopReason != StopReason::NotRequested) { finish(id, false); return; }
            if (!account->hasProfile()) { finish(id, false, "This Microsoft account has no Minecraft Java profile."); return; }
            auto accounts = APPLICATION->accounts();
            accounts->addAccount(account);
            if (!accounts->defaultAccount()) accounts->setDefaultAccount(account);
            accounts->saveList();
            m_records[id].loginAccountId = account->internalId();
            finish(id, true);
        });
        task->start();
        return;
    }

    if (record.operation == "account.refresh") {
        const auto accountId = record.parameters.value("account").toString();
        const auto account = findAccount(accountId);
        if (!account || account->internalId() != accountId) { finish(id, false, "Account not found."); return; }
        // refresh() otherwise returns somebody else's in-flight AuthFlow.
        if (account->currentTask()) { finish(id, false, "Account authentication is already running."); return; }
        auto task = account->refresh();
        if (!task) { finish(id, true); return; }
        watchTask(id, task, "正在刷新账户");
        // Keep AccountData alive until the refresh settles, even if the model removes the account.
        connect(task.get(), &Task::finished, this, [this, id, task, account]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            if (task->wasSuccessful() && findAccount(account->internalId()) == account) APPLICATION->accounts()->saveList();
            finish(id, task->wasSuccessful(), task->wasSuccessful() ? QString() : task->failReason());
        });
        task->start();
        return;
    }

    if (record.operation == "resource.install") {
        const auto parameters = record.parameters;
        auto* instance = record.target.data();
        if (!instance) { finish(id, false, "Minecraft instance not found."); return; }
        const auto kind = parameters.value("kind").toString();
        const bool allowRunning = kind == "resourcepacks" || kind == "texturepacks" || kind == "shaderpacks";
        const auto writable = [this, id, target = record.target, reference = record.instanceReference, allowRunning] {
            if (m_records[id].stopReason != StopReason::NotRequested) { finish(id, false); return false; }
            if (!stillBound(target, reference)) {
                finish(id, false, "The target instance changed during installation.");
                return false;
            }
            if (target->isRunning() && !allowRunning) {
                finish(id, false, "Resources cannot be installed while the instance is running.");
                return false;
            }
            if (target->isRunning()) m_records[id].status = "Warning: reload the resource pack or shader list after installation.";
            return true;
        };
        if (!writable()) return;
        const auto model = findResourceModel(instance, kind, parameters.value("world").toString());
        if (!model) { finish(id, false, "Unknown or unavailable resource kind."); return; }
        ApiSupport::ensureResourceModelReady(model);
        if (!writable()) return;
        const auto commit = [this, id, model, writable, instanceId = record.instanceId](const QString& path) {
            if (!writable()) return;
            if (!model->installResource(path)) finish(id, false, "The resource could not be installed.");
            else finish(id, true, {}, instanceId);
        };
        const auto source = parameters.value("source").toString().trimmed();
        const QUrl url(source, QUrl::TolerantMode);
        QString localPath;
        if (QFileInfo::exists(source)) localPath = QFileInfo(source).absoluteFilePath();
        else if (url.isLocalFile()) localPath = url.toLocalFile();
        if (!localPath.isEmpty()) {
            commit(localPath);
            return;
        }
        if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https")) {
            finish(id, false, "Resource source is neither a local file nor an HTTP(S) URL.");
            return;
        }
        const auto fileName = QFileInfo(url.path()).fileName();
        if (fileName.isEmpty() || fileName == "." || fileName == ".." || fileName.contains(':') || fileName.contains('\\')) {
            finish(id, false, "The resource URL does not contain a valid file name.");
            return;
        }
        // Never share a staging path across concurrent downloads with the same basename.
        const auto staging = std::make_shared<QTemporaryDir>();
        if (!staging->isValid()) { finish(id, false, staging->errorString()); return; }
        auto job = makeShared<NetJob>("NeoTask::DownloadResource", APPLICATION->network());
        job->addNetAction(Net::Request::makeFile(url, staging->filePath(fileName)));
        watchTask(id, job);
        connect(job.get(), &Task::finished, this, [this, id, job, staging, fileName, commit]() {
            if (!m_records.contains(id) || m_records[id].finished) return;
            if (!job->wasSuccessful()) { finish(id, false, job->failReason()); return; }
            commit(staging->filePath(fileName));
        });
        job->start();
        return;
    }

    finish(id, false, "Unsupported neo task operation.");
}

void AsyncTaskRuntime::pruneRecords()
{
    while (m_order.size() > 200) {
        bool removed = false;
        for (int i = 0; i < m_order.size(); ++i) {
            const auto id = m_order.at(i);
            if (!m_records.contains(id) || !m_records.value(id).finished) continue;
            m_records.remove(id);
            m_order.removeAt(i);
            removed = true;
            break;
        }
        if (!removed) break;
    }
}

static QString journalPath()
{
    return QDir(APPLICATION->dataRoot()).filePath("neo-tasks.json");
}

void AsyncTaskRuntime::loadJournal()
{
    QFile file(journalPath());
    if (!file.open(QIODevice::ReadOnly)) return;
    const auto document = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (!document.isArray()) return;
    bool rewrite = false;
    for (const auto& value : document.array()) {
        const auto object = value.toObject();
        const auto id = object.value("taskId").toString();
        if (id.isEmpty() || m_records.contains(id)) {
            rewrite = true;
            continue;
        }
        Record record;
        record.id = id;
        record.operation = object.value("operation").toString();
        record.state = object.value("state").toString("interrupted");
        record.instanceId = object.value("instanceId").toString();
        record.createdInstanceId = object.value("createdInstanceId").toString();
        record.createdInstanceReference = object.value("createdInstanceReference").toString();
        record.sourceInstanceReference = object.value("sourceInstanceReference").toString();
        record.sourceInstanceId = object.value("sourceInstanceId").toString();
        record.instanceReference = object.value("instanceReference").toString();
        record.pid = static_cast<qint64>(object.value("pid").toDouble());
        record.startedAt = static_cast<qint64>(object.value("startedAt").toDouble());
        record.progress = static_cast<qint64>(object.value("progress").toDouble());
        record.total = static_cast<qint64>(object.value("total").toDouble());
        record.queuedAt = static_cast<qint64>(object.value("createdAt").toDouble());
        record.finishedAt = static_cast<qint64>(object.value("finishedAt").toDouble());
        record.finished = true;
        if (!QStringList{ "succeeded", "failed", "cancelled", "interrupted" }.contains(record.state)) {
            record.state = "interrupted";
        }
        // No previous process can authenticate an owner. Drop every field not
        // on the public allow-list, including legacy idempotency keys.
        rewrite |= object != snapshot(record);
        m_records.insert(id, record);
        m_order.append(id);
    }
    // Scrub valid pre-upgrade journals even if the user only lists tasks.
    if (rewrite) saveJournal();
}

void AsyncTaskRuntime::saveJournal() const
{
    QJsonArray tasks;
    const int start = qMax(0, m_order.size() - 100);
    for (int i = start; i < m_order.size(); ++i) {
        tasks.append(snapshot(m_records.value(m_order.at(i))));
    }
    QSaveFile file(journalPath());
    const auto bytes = QJsonDocument(tasks).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        qWarning() << "Could not update the Neo task journal:" << file.errorString();
}
