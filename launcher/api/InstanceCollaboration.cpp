// SPDX-License-Identifier: MPL-2.0
#include "InstanceCollaboration.h"

#include <QDir>
#include <QFileInfo>
#include <QUuid>
#include <algorithm>
#include <utility>
#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "InstanceStore.h"
#include "api/ApiTypes.h"
#include "api/LauncherApiObjects.h"
#include "settings/Setting.h"
#include "settings/SettingsObject.h"

namespace {
using LauncherApiModel::InstanceObject;

BaseInstance* resolveInstance(const QString& reference)
{
    if (reference.isEmpty() || !APPLICATION_DYN || !APPLICATION->instances()) return nullptr;
    return InstanceObject::resolve(reference).get();
}

QString canonicalReference(const QString& reference)
{
    return InstanceObject::referenceFor(resolveInstance(reference));
}

QJsonObject conflict(const QString& code, const QString& message)
{
    auto error = ApiResult::failure(message, 2);
    error.insert("errorCode", code);
    return error;
}

QJsonObject readOnlyStore()
{
    return conflict("instance_read_only", InstanceCollaboration::tr("This Prism store is read-only. Copy the instance to a writable store before modifying or launching it."));
}

// Source leases and scheduler reservations do not necessarily imply a store write.
bool reservesSourceOnly(const QString& op, const QJsonObject& p)
{
    return op == "instance.copy" || op == "instance.export" || op == "resource.export-list" ||
           op == "instance.diagnostics.analyze" || op == "instance.diagnostics.prepare" || op == "instance.log.upload" ||
           op == "instance.screenshot.upload" || op == "instance.screenshot.upload-album" || op == "java.diagnose" ||
           op == "instance.create-shortcut" ||
           (op == "instance.store-transfer" && p.value("mode").toString("copy").compare("copy", Qt::CaseInsensitive) == 0) ||
           (op == "instance.world.copy-to" && !p.contains("targetInstance"));
}

QString settingField(const QString& key)
{
    if (key == "name" || key == "notes" || key == "iconKey") return key;
    return "setting:" + key;
}

// Reads establish a version only for fields actually shown to this editor.
QStringList fieldsFor(const QString& op, const QJsonObject& p, bool& write)
{
    write = false;
    if (op == "instance.info" || op == "instance.get" || op == "instance.list")
        return { "name", "group", "iconKey", "notes" };
    if (op.startsWith("settings.")) {
        write = op == "settings.set" || op == "settings.reset" || op == "settings.import";
        if (op == "settings.import") {
            QStringList fields;
            for (const auto& key : p.value("values").toObject().keys()) fields << settingField(key);
            return fields;
        }
        if (p.contains("key")) return { settingField(p.value("key").toString()) };
        return { "settings" };
    }
    if (op == "instance.components.list" || op == "instance.component.read-json") return { "components" };
    if (op == "resource.resolve-dependency") return {};
    if (op == "resource.list") return { "resources" };
    if (op.endsWith(".read") || op.endsWith(".list") || op.endsWith(".subscribe") || op.endsWith(".stat") ||
        op.endsWith(".info") || op.endsWith(".versions") || op.endsWith(".export") || op.endsWith(".snapshot") ||
        op == "instance.stop" || op == "instance.kill" || op == "instance.icon" || op == "instance.folder-path" ||
        op == "instance.open-folder" || op == "instance.export-files" || op == "instance.custom-ui.state" ||
        op == "resource.icon" || op == "resource.inspect" || op == "resource.updates.check" || op == "vanilla-instance.provenance") return {};
    write = true;
    if (op == "instance.rename") return { "name" };
    if (op == "instance.group") return { "group" };
    if (op == "instance.set-icon") return { "iconKey" };
    if (op == "instance.set-notes") return { "notes" };
    if (op.startsWith("instance.component") || op == "instance.special-loader.install") return { "components" };
    if (op.startsWith("instance.world.")) return { "worlds", "resources" };
    if (op.startsWith("resource.")) return { "resources" };
    if (op == "instance.delete" || op == "instance.store-transfer" || op == "instance.update" || op == "instance.managed-pack.update" || op == "instance.copy") return { "all" };
    if (op == "instance.launch" || op == "server.start") return { "running" };
    return { "files" };
}
}

InstanceCollaboration& InstanceCollaboration::instance()
{
    static InstanceCollaboration shared;
    return shared;
}

QJsonObject InstanceCollaboration::requireWritable(const BaseInstance* instance, const QString& operation, const QJsonObject& parameters)
{
    if (instance && !reservesSourceOnly(operation, parameters) && !APPLICATION->instances()->isInstanceWritable(instance->id()))
        return readOnlyStore();
    return {};
}

QJsonObject InstanceCollaboration::checkDestination(const QString& path)
{
    if (path.isEmpty() || !APPLICATION_DYN || !APPLICATION->instanceStores()) return {};
    // Resolve existing ancestors even for a new nested destination under a symlink.
    QFileInfo ancestor(path);
    while (!ancestor.exists()) {
        const auto parent = ancestor.absolutePath();
        if (parent == ancestor.absoluteFilePath()) return {};
        ancestor.setFile(parent);
    }
    const auto resolved = ancestor.canonicalFilePath();
    if (resolved.isEmpty()) return {};
    for (const auto& store : APPLICATION->instanceStores()->stores()) {
        if (!store.isPrism() || store.writable || store.path.isEmpty()) continue;
        const auto relative = QDir(InstanceStoreRegistry::normalizePath(store.path)).relativeFilePath(resolved);
        if (QDir::isRelativePath(relative) && relative != ".." && !relative.startsWith("../")) return readOnlyStore();
    }
    return {};
}

void InstanceCollaboration::observe()
{
    if (!APPLICATION_DYN || !APPLICATION->instances() || m_list == APPLICATION->instances()) return;
    m_list = APPLICATION->instances();
    connect(m_list, &InstanceList::instancesChanged, this, &InstanceCollaboration::reconcile);
    connect(m_list, &InstanceList::dataChanged, this, [this](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
        if (!roles.contains(InstanceList::GroupRole)) return;
        for (int i = first.row(); i >= 0 && i <= last.row() && i < m_list->count(); ++i)
            notify(InstanceObject::referenceFor(m_list->at(i)), { "group" });
    });
    reconcile();
}

void InstanceCollaboration::reconcile()
{
    QHash<QString, QPointer<BaseInstance>> models;
    for (int i = 0; i < m_list->count(); ++i) {
        auto* model = m_list->at(i);
        const auto id = InstanceObject::referenceFor(model);
        models.insert(id, model);
        if (m_models.value(id) == model) continue;
        auto onSetting = [this, id, model](const Setting& key) {
            if (m_models.value(id) == model) notify(id, { settingField(key.id()), "settings" });
        };
        const auto* settings = m_list->settingsSignalsAt(i);
        connect(settings, &SettingsObject::SettingChanged, this, onSetting);
        connect(settings, &SettingsObject::settingReset, this, onSetting);
        connect(model, &BaseInstance::runningStatusChanged, this, [this, id, model] {
            if (m_models.value(id) == model) notify(id, { "running" });
        });
    }
    if (m_models == models) return;
    for (const auto& id : m_models.keys()) {
        if (models.contains(id) && (InstanceList::hasUuidPrefix(id) || models.value(id) == m_models.value(id))) continue;
        m_owners.remove(id);
        m_versions.remove(id);
        for (auto& seen : m_seen) seen.remove(id);
    }
    m_models.swap(models);
    notify({}, { "list" });
}

void InstanceCollaboration::notify(const QString& id, const QStringList& fields)
{
    auto* model = id.isEmpty() || !APPLICATION_DYN || !APPLICATION->instances() ? nullptr : APPLICATION->instances()->getInstanceByIdOrUuid(id);
    if (!id.isEmpty() && !model) return;
    const auto reference = InstanceObject::referenceFor(model);
    const auto legacyId = model ? model->id() : QString();
    const auto revision = ++m_revision;
    for (const auto& field : fields) m_versions[reference][field] = revision;
    emit changedWithReference(legacyId, reference, fields, revision);
    emit changed(legacyId, fields, revision);
}

bool InstanceCollaboration::lockedByOther(const QString& id, const QString& session) const
{
    const auto owner = m_owners.value(canonicalReference(id));
    return !owner.isEmpty() && owner != (session.isEmpty() ? QStringLiteral("classic") : session);
}

QJsonObject InstanceCollaboration::status(const QString& reference, const QString& session) const
{
    auto* model = reference.isEmpty() || !APPLICATION_DYN || !APPLICATION->instances() ? nullptr : InstanceObject::resolve(reference).get();
    const auto id = InstanceObject::referenceFor(model);
    if (id.isEmpty()) return ApiResult::failure(tr("Instance not found."), 2);
    const auto owner = m_owners.value(id);
    return ApiResult::success(QJsonObject{ { "instance", model->id() }, { "instanceReference", id },
                                           { "owner", owner }, { "locked", !owner.isEmpty() }, { "mine", owner == session } });
}

QJsonObject InstanceCollaboration::lock(const QString& reference, const QString& session, bool acquire)
{
    observe();
    const auto id = canonicalReference(reference);
    if (id.isEmpty() || session.isEmpty()) return ApiResult::failure(tr("Instance or session not found."), 2);
    if (lockedByOther(id, session)) return conflict("instance_locked", tr("Another session holds the instance lock."));
    if (acquire != m_owners.contains(id)) {
        if (acquire) {
            for (const auto& active : std::as_const(m_active))
                if (active.write && (active.id == id || active.id.isEmpty()) && active.session != session)
                    return conflict("instance_busy", tr("An instance operation is still running."));
            m_owners.insert(id, session);
        } else m_owners.remove(id);
        notify(id, { "lock" });
    }
    return status(id, session);
}

void InstanceCollaboration::disconnectSession(const QString& session)
{
    m_seen.remove(session);
    for (const auto& id : m_owners.keys(session)) {
        m_owners.remove(id);
        notify(id, { "lock" });
    }
}

QJsonObject InstanceCollaboration::begin(const QString& session, const QString& op, const QJsonObject& p, QString& token, bool parallelDownload)
{
    token.clear();
    const auto storeId = p.value("targetStoreId").toString().trimmed();
    if (!storeId.isEmpty() && APPLICATION_DYN && APPLICATION->instanceStores()) {
        const auto* store = APPLICATION->instanceStores()->find(storeId);
        if (store && store->isPrism() && !store->writable) return readOnlyStore();
    }
    QString destination;
    if (op.startsWith("instance.convert.")) destination = p.value("target").toString();
    else if (op == "instance.create-shortcut") destination = p.value("path").toString().trimmed();
    else if (op == "instance.world.export") destination = p.value("output").toString();
    else if (op == "instance.export" || op == "instance.diagnostics.export") destination = p.value("output").toString().trimmed();
    if (!destination.isEmpty()) {
        const auto denied = checkDestination(destination);
        if (!denied.isEmpty()) return denied;
    }
    const bool global = op == "startup.migrate" || op == "startup.set-data-location" || op == "sync.profile.apply" ||
                        op == "instance-store.remove" || op == "instance-store.update";
    const bool list = op == "instance.list";
    if (!global && !list && !p.contains("instance") && !p.contains("targetInstance")) return {};
    if (op.startsWith("settings.") && p.value("scope").toString().toLower() != "instance") return {};
    if (op.startsWith("instance.lock.")) return {};
    observe();
    const auto requested = op == "instance.world.copy-to" && p.contains("targetInstance")
                                    ? p.value("targetInstance").toString()
                                    : p.value("instance").toString(p.value("targetInstance").toString());
    const auto* model = global || list ? nullptr : resolveInstance(requested);
    const auto id = InstanceObject::referenceFor(model);
    if (id.isEmpty() && !global && !list) {
        if (InstanceList::hasUuidPrefix(requested)) return ApiResult::failure(tr("Instance not found."), 2);
        return {};
    }
    bool write = global;
    auto fields = global ? QStringList{ "all" } : fieldsFor(op, p, write);
    // Even a stateless snapshot loads instance-supplied scripts with write access.
    const bool loadsPanel = op == "instance.custom-ui.snapshot" && !p.contains("sessionId");
    if (model && (write || loadsPanel)) {
        const auto denied = requireWritable(model, op, p);
        if (!denied.isEmpty()) return denied;
    }
    if (fields.isEmpty()) return {};
    if (fields == QStringList{ "settings" } && m_models.value(id)) {
        fields.clear();
        for (const auto& key : m_models.value(id)->settings()->settingIds())
            if (key.contains(p.value("filter").toString(), Qt::CaseInsensitive)) fields << settingField(key);
    }
    if (write) {
        if (lockedByOther(id, session) || (global && std::any_of(m_owners.cbegin(), m_owners.cend(), [&](const auto& owner) { return owner != session; })))
            return conflict("instance_locked", tr("Another session holds the instance lock."));
        for (const auto& active : std::as_const(m_active)) {
            if (!active.write || (!global && !active.id.isEmpty() && active.id != id)) continue;
            // Only scheduler-managed downloads reserve their concrete paths.
            if (parallelDownload && active.parallelDownload && active.session == session) continue;
            // Only known internal sub-operations may borrow the same lease.
            if (active.session == session && active.id == id &&
                ((active.operation == "resource.install-with-dependencies" && op == "resource.install-version") ||
                 ((active.operation == "resource.install-version" || active.operation == "resource.install-with-dependencies" ||
                   active.operation == "instance.world.copy") && op == "instance.world.import"))) continue;
            const auto disk = [](const QStringList& keys) {
                return keys.contains("files") || keys.contains("components") || keys.contains("resources") || keys.contains("running");
            };
            if (fields.contains("all") || active.fields.contains("all") || (disk(fields) && disk(active.fields)) ||
                std::any_of(fields.cbegin(), fields.cend(), [&](const auto& key) { return active.fields.contains(key); }))
                return conflict("instance_busy", tr("A conflicting instance operation is still running."));
        }
        const auto seen = m_seen.value(session).value(id);
        for (const auto& key : fields) {
            // A resource list describes many independent files. An unrelated
            // addition must not invalidate every other install in the queue.
            if (key == "running" || key == "resources" || key == "worlds" || key == "files" || key == "all") continue;
            if (seen.contains(key) && seen.value(key) < m_versions.value(id).value(key))
                return conflict("stale_write", tr("This field changed in another session. Refresh before saving."));
        }
    }
    token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_active.insert(token, { session, op, id, fields, write, m_revision, parallelDownload });
    if (!m_seen.contains(session)) m_seen.insert(session, {});
    return {};
}

void InstanceCollaboration::end(const QString& token, bool success)
{
    if (token.isEmpty()) return;
    const auto access = m_active.take(token);
    if (!success || access.session.isEmpty() || (!access.id.isEmpty() && !m_models.value(access.id))) return;
    if (access.write) {
        QStringList missing;
        for (const auto& key : access.fields)
            if (m_versions.value(access.id).value(key) <= access.started) missing << key;
        if (!missing.isEmpty()) notify(access.id, missing);
    }
    auto editor = m_seen.find(access.session);
    if (editor == m_seen.end()) return;
    auto remember = [&](const QString& id) {
        auto& seen = (*editor)[id];
        for (const auto& key : access.fields) {
            // Background dashboard refreshes must not acknowledge a stale edit.
            if (access.id.isEmpty() && seen.contains(key)) continue;
            seen[key] = access.write ? m_revision : access.started;
        }
    };
    if (!access.id.isEmpty()) remember(access.id);
    else if (!access.write) for (const auto& id : m_models.keys()) remember(id);
}
