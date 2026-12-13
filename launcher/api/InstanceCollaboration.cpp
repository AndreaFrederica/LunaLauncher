// SPDX-License-Identifier: MPL-2.0
#include "InstanceCollaboration.h"

#include <QUuid>
#include <algorithm>
#include <utility>
#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "api/ApiTypes.h"
#include "api/LauncherApiObjects.h"
#include "settings/Setting.h"
#include "settings/SettingsObject.h"

namespace {
QString canonicalId(const QString& reference)
{
    if (reference.isEmpty() || !APPLICATION_DYN || !APPLICATION->instances()) return {};
    auto* model = LauncherApiModel::InstanceObject::resolve(reference).get();
    return model ? model->id() : QString();
}

QJsonObject conflict(const QString& code, const QString& message)
{
    auto error = ApiResult::failure(message, 2);
    error.insert("errorCode", code);
    return error;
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
    if (op.startsWith("resource.") || op.startsWith("instance.world.")) return { "resources" };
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

void InstanceCollaboration::observe()
{
    if (!APPLICATION_DYN || !APPLICATION->instances() || m_list == APPLICATION->instances()) return;
    m_list = APPLICATION->instances();
    connect(m_list, &InstanceList::instancesChanged, this, &InstanceCollaboration::reconcile);
    connect(m_list, &InstanceList::dataChanged, this, [this](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
        if (!roles.contains(InstanceList::GroupRole)) return;
        for (int i = first.row(); i >= 0 && i <= last.row() && i < m_list->count(); ++i)
            notify(m_list->at(i)->id(), { "group" });
    });
    reconcile();
}

void InstanceCollaboration::reconcile()
{
    QHash<QString, QPointer<BaseInstance>> models;
    for (int i = 0; i < m_list->count(); ++i) {
        auto* model = m_list->at(i);
        const auto id = model->id();
        models.insert(id, model);
        if (m_models.value(id) == model) continue;
        auto onSetting = [this, id, model](const Setting& key) {
            if (m_models.value(id) == model) notify(id, { settingField(key.id()), "settings" });
        };
        connect(model->settings(), &SettingsObject::SettingChanged, this, onSetting);
        connect(model->settings(), &SettingsObject::settingReset, this, onSetting);
        connect(model, &BaseInstance::runningStatusChanged, this, [this, id] { notify(id, { "running" }); });
    }
    if (m_models == models) return;
    for (const auto& id : m_models.keys()) {
        if (models.contains(id)) continue;
        m_owners.remove(id);
        m_versions.remove(id);
        for (auto& seen : m_seen) seen.remove(id);
    }
    m_models.swap(models);
    notify({}, { "list" });
}

void InstanceCollaboration::notify(const QString& id, const QStringList& fields)
{
    ++m_revision;
    for (const auto& field : fields) m_versions[id][field] = m_revision;
    emit changed(id, fields, m_revision);
}

bool InstanceCollaboration::lockedByOther(const QString& id, const QString& session) const
{
    const auto owner = m_owners.value(id);
    return !owner.isEmpty() && owner != (session.isEmpty() ? QStringLiteral("classic") : session);
}

QJsonObject InstanceCollaboration::status(const QString& reference, const QString& session) const
{
    const auto id = canonicalId(reference);
    if (id.isEmpty()) return ApiResult::failure(tr("Instance not found."), 2);
    const auto owner = m_owners.value(id);
    return ApiResult::success(QJsonObject{ { "instance", id }, { "owner", owner }, { "locked", !owner.isEmpty() }, { "mine", owner == session } });
}

QJsonObject InstanceCollaboration::lock(const QString& reference, const QString& session, bool acquire)
{
    observe();
    const auto id = canonicalId(reference);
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

QJsonObject InstanceCollaboration::begin(const QString& session, const QString& op, const QJsonObject& p, QString& token)
{
    token.clear();
    const bool global = op == "startup.migrate" || op == "startup.set-data-location" || op == "sync.profile.apply" ||
                        op == "instance-store.remove" || op == "instance-store.update";
    const bool list = op == "instance.list";
    if (!global && !list && !p.contains("instance") && !p.contains("targetInstance")) return {};
    if (op.startsWith("settings.") && p.value("scope").toString().toLower() != "instance") return {};
    if (op.startsWith("instance.lock.")) return {};
    observe();
    const auto id = canonicalId(p.value("instance").toString(p.value("targetInstance").toString()));
    if (id.isEmpty() && !global && !list) return {};
    bool write = global;
    auto fields = global ? QStringList{ "all" } : fieldsFor(op, p, write);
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
            if (key == "running" || key == "resources" || key == "files" || key == "all") continue;
            if (seen.contains(key) && seen.value(key) < m_versions.value(id).value(key))
                return conflict("stale_write", tr("This field changed in another session. Refresh before saving."));
        }
    }
    token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_active.insert(token, { session, op, id, fields, write, m_revision });
    if (!m_seen.contains(session)) m_seen.insert(session, {});
    return {};
}

void InstanceCollaboration::end(const QString& token, bool success)
{
    if (token.isEmpty()) return;
    const auto access = m_active.take(token);
    if (!success || access.session.isEmpty()) return;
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
