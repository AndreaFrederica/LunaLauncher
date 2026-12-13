// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QByteArray>
#include <QQueue>
#include <QThreadPool>

class Application;
class QEventLoop;
class QLocalServer;
class QLocalSocket;

#include "api/LauncherApi.h"

class McpServer final : public QObject {
    Q_OBJECT

   public:
    explicit McpServer(QObject* parent = nullptr);
    ~McpServer() override;
    static QLocalServer* listenForNeoUi(const QString& instanceId, Application* owner);
    static bool attachToClassic(const QString& instanceId, QObject* owner);

   public slots:
    void start();

   signals:
    void stdioClosed();

   private:
    void consumeInput(const QByteArray& bytes);
    void finishSession();
    QLocalSocket* m_socket = nullptr;
    void handleMessage(const QJsonObject& request);
    void writeMessage(const QJsonObject& message);
    void writeResult(const QJsonValue& id, const QJsonValue& result);
    void writeOperationResult(const QJsonValue& id, const QJsonObject& result, bool native);
    void writeError(const QJsonValue& id, int code, const QString& message);
    QJsonArray tools() const;
    void executeOperation(const QJsonValue& id, const QString& operation, const QJsonObject& arguments,
                          const QJsonObject& metadata, bool native);
    void enqueueOperation(const QJsonValue& id, const QString& operation, const QJsonObject& arguments,
                          const QJsonObject& metadata, bool native);
    void runWrite(const QJsonValue& id, const QString& operation, const QJsonObject& arguments,
                  const QJsonObject& metadata, bool native, bool control);
    void startNext();
    QJsonObject schedulerStatus() const;
    QJsonValue requestInteraction(const QString& prompt, bool secret, const QJsonArray* choices, const QJsonObject& context = {});
    void disconnectInput();

    QByteArray m_input;
    bool m_disconnected = false;
    int m_dispatchDepth = 0;
    bool m_discardingLine = false;
    struct PendingOperation {
        QJsonValue id;
        QString operation;
        QJsonObject arguments;
        QJsonObject metadata;
        bool native = false;
        bool highPriority = false;
        QString conflictKey;
    };

    LauncherApi m_service;
    QQueue<PendingOperation> m_pending;
    bool m_writeActive = false;
    QString m_activeWriteKey;
    qint64 m_completedWrites = 0;
    LauncherApi* m_activeService = nullptr;
    QJsonValue m_activeRequestId;
    bool m_cancelled = false;
    QEventLoop* m_interactionLoop = nullptr;
    QString m_interactionId;
    QJsonValue m_interactionAnswer;
    int m_choiceCount = -1;
    QJsonArray m_choiceOptions;
    QThreadPool m_backgroundPool;
};
