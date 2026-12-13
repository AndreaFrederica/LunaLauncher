// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QAction>
#include <QMenu>
#include <QPointer>
#include <memory>

#include "Application.h"
#include "InstanceList.h"
#include "api/InstanceCollaboration.h"

namespace ClassicInstanceAccess {
inline const QString session = QStringLiteral("classic");

// A session lock never grants write access to a read-only Store. Check the
// current model at dispatch time too, not only when enabling UI actions.
inline bool readOnly(const QString& id)
{
    auto* app = APPLICATION_DYN;
    return id.isEmpty() || !app || !app->instances() || !app->instances()->isInstanceWritable(id);
}

// A physical copy only needs to read the source, but still respects other sessions.
inline bool lockedByOther(const QString& id)
{
    return InstanceCollaboration::instance().lockedByOther(id, session);
}

inline bool locked(const QString& id)
{
    return readOnly(id) || lockedByOther(id);
}

// Settings pages also edit detached models (e.g. before a store commit).
// Do not confuse an unregistered model with a read-only store, nor grant
// the permissions of another model whose directory name happens to match.
inline bool locked(const BaseInstance* instance)
{
    auto* app = APPLICATION_DYN;
    if (!instance || instance->storeReadOnly() || !app || !app->instances())
        return true;
    const auto id = instance->id();
    if (const auto* current = app->instances()->getInstanceById(id))
        return current != instance || locked(id);
    return instance->instanceRoot().isEmpty() || !InstanceCollaboration::checkDestination(instance->instanceRoot()).isEmpty();
}

inline bool owned(const QString& id)
{
    return InstanceCollaboration::instance().status(id, session).value("data").toObject().value("mine").toBool();
}

// The model's menu connects launch modes and profiler writes directly. Keep
// those actions off the visible menu so shortcuts also recheck current access.
inline void populateLaunchMenu(QMenu* menu, BaseInstance* instance)
{
    if (!instance || locked(instance->id())) return;
    auto commands = std::make_shared<QMenu>();
    instance->populateLaunchMenu(commands.get());
    const QPointer<BaseInstance> target(instance);
    for (auto* command : commands->actions()) {
        if (command->isSeparator()) {
            menu->addSeparator()->setText(command->text());
            continue;
        }
        auto* action = menu->addAction(command->text());
        action->setShortcuts(command->shortcuts());
        command->setShortcuts(QList<QKeySequence>{});
        action->setEnabled(command->isEnabled());
        action->setCheckable(command->isCheckable());
        action->setChecked(command->isChecked());
        action->setData(command->data());
        // Triggering a profiler can rebuild the visible menu synchronously.
        QObject::connect(action, &QAction::triggered, menu, [callback = std::shared_ptr<QAction>(commands, command), target] {
            if (!target || locked(target->id()) || APPLICATION->instances()->getInstanceById(target->id()) != target.data()) return;
            callback->trigger();
        });
    }
}

// Some modal helpers write before returning to their caller. Keep a foreign
// session from locking midway, without releasing an explicit Classic lock.
class ModalWrite {
    Q_DISABLE_COPY(ModalWrite)
   public:
    explicit ModalWrite(const QString& id) : m_id(id), m_owned(owned(id))
    {
        m_allowed = !readOnly(id) && (m_owned || InstanceCollaboration::instance().lock(id, session, true).value("ok").toBool());
    }
    ~ModalWrite()
    {
        if (m_allowed && !m_owned) InstanceCollaboration::instance().lock(m_id, session, false);
    }
    explicit operator bool() const { return m_allowed && !readOnly(m_id); }

   private:
    QString m_id;
    bool m_owned;
    bool m_allowed;
};
}  // namespace ClassicInstanceAccess
