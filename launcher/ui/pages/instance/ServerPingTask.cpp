#include <Json.h>
#include "McClient.h"
#include "McResolver.h"
#include "ServerPingTask.h"

namespace {
int getOnlinePlayers(const QJsonObject& data)
{
    const auto online = Json::requireIsType<QJsonObject>(data, "players").and_then([](const QJsonObject& players) {
        return Json::requireIsType<int>(players, "online", "players.online");
    });
    if (!online) {
        qWarning() << "server ping failed to parse response" << online.error();
        return 0;
    }
    if (*online < 0) {
        qWarning() << "server ping returned negative players.online" << *online;
        return 0;
    }
    return *online;
}
}  // namespace

void ServerPingTask::executeTask()
{
    const auto current = [this, generation = ++m_queryGeneration] {
        return generation == m_queryGeneration && isRunning();
    };
    const auto failedQuery = [this, current](const QString& error) {
        if (current())
            emitFailed(error);
    };
    m_outputData = QJsonObject{};
    m_outputOnlinePlayers = -1;
    qDebug() << "Querying status of" << QString("%1:%2").arg(m_domain).arg(m_port);

    // Resolve the actual IP and port for the server
    McResolver* resolver = new McResolver(this, m_domain, m_port);
    connect(resolver, &McResolver::succeeded, this, [this, current, failedQuery](QString ip, int port) {
        if (!current())
            return;
        qDebug().nospace().noquote() << "Resolved address for " << m_domain << ": " << ip << ":" << port;

        // Now that we have the IP and port, query the server
        McClient* client = new McClient(this, m_domain, ip, port);

        connect(client, &McClient::succeeded, this, [this, current](QJsonObject data) {
            if (!current())
                return;
            m_outputData = data;
            m_outputOnlinePlayers = getOnlinePlayers(data);
            qDebug() << "Online players:" << m_outputOnlinePlayers;
            emitSucceeded();
        });
        connect(client, &McClient::failed, this, failedQuery);

        // Delete McClient object when done
        connect(client, &McClient::finished, client, &McClient::deleteLater);
        client->getStatusData();
    });
    connect(resolver, &McResolver::failed, this, failedQuery);

    // Delete McResolver object when done
    connect(resolver, &McResolver::finished, resolver, &McResolver::deleteLater);
    resolver->ping();
}
