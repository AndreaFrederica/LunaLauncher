#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <tasks/Task.h>

class ServerPingTask : public Task {
    Q_OBJECT
   public:
    explicit ServerPingTask(QString domain, int port) : Task(), m_domain(domain), m_port(port) { setAbortable(true); }
    ~ServerPingTask() override = default;
    int m_outputOnlinePlayers = -1;
    QJsonObject m_outputData;

   private:
    QString m_domain;
    int m_port;
    quint64 m_queryGeneration = 0;

   protected:
    virtual void executeTask() override;
};
