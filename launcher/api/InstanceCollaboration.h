// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>

class BaseInstance;
class InstanceList;

// Main-thread coordination only. Instance data stays in the Prism models.
class InstanceCollaboration final : public QObject {
    Q_OBJECT
public:
    static InstanceCollaboration& instance();
    static QJsonObject requireWritable(const BaseInstance* instance, const QString& operation = {}, const QJsonObject& parameters = {});
    static QJsonObject checkDestination(const QString& path);
    void observe();
    qint64 revision() const { return m_revision; }
    bool lockedByOther(const QString& id, const QString& session = {}) const;
    QJsonObject lock(const QString& id, const QString& session, bool acquire);
    QJsonObject status(const QString& id, const QString& session) const;
    void disconnectSession(const QString& session);
    QJsonObject begin(const QString& session, const QString& operation, const QJsonObject& parameters, QString& token, bool parallelDownload = false);
    void end(const QString& token, bool success);
    void notify(const QString& id, const QStringList& fields);

signals:
    void changedWithReference(const QString& instanceId, const QString& reference, const QStringList& fields, qint64 revision);
    void changed(const QString& instanceId, const QStringList& fields, qint64 revision);

private:
    InstanceCollaboration() = default;
    void reconcile();
    struct Access {
        QString session;
        QString operation;
        QString id;
        QStringList fields;
        bool write;
        qint64 started;
        bool parallelDownload;
    };
    QPointer<InstanceList> m_list;
    QHash<QString, QPointer<BaseInstance>> m_models;
    QHash<QString, QString> m_owners;
    QHash<QString, Access> m_active;
    using Versions = QHash<QString, QHash<QString, qint64>>;
    Versions m_versions;
    QHash<QString, Versions> m_seen;
    qint64 m_revision = 0;
};
