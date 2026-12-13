// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "api/InstanceCollaboration.h"

namespace ClassicInstanceAccess {
inline const QString session = QStringLiteral("classic");

inline bool locked(const QString& id)
{
    return InstanceCollaboration::instance().lockedByOther(id, session);
}
inline bool owned(const QString& id)
{
    return InstanceCollaboration::instance().status(id, session).value("data").toObject().value("mine").toBool();
}

// Some modal helpers write before returning to their caller. Keep a foreign
// session from locking midway, without releasing an explicit Classic lock.
class ModalWrite {
    Q_DISABLE_COPY(ModalWrite)
   public:
    explicit ModalWrite(const QString& id) : m_id(id), m_owned(owned(id))
    {
        m_allowed = m_owned || InstanceCollaboration::instance().lock(id, session, true).value("ok").toBool();
    }
    ~ModalWrite()
    {
        if (m_allowed && !m_owned) InstanceCollaboration::instance().lock(m_id, session, false);
    }
    explicit operator bool() const { return m_allowed; }

   private:
    QString m_id;
    bool m_owned;
    bool m_allowed;
};
}  // namespace ClassicInstanceAccess
