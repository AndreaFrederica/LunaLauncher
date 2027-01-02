// SPDX-License-Identifier: MPL-2.0

#include "McpServer.h"
#include "StartupDiagnostics.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QLocalServer>
#include <QLocalSocket>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QThread>
#include <QDir>
#include <QStandardPaths>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QIODevice>
#include <QTextStream>
#include <QTimer>
#include <QUuid>
#include <QSet>
#include <QtConcurrentRun>

#include <functional>
#include <memory>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#include <cerrno>
#include <QSocketNotifier>
#endif

#include "Application.h"
#include "api/LauncherApi.h"
#include "api/LauncherApiStreams.h"
#include "api/LauncherApiObjects.h"
#include "api/AsyncTaskRuntime.h"
#include "cli/UserInteraction.h"
#include "api/ApiTypes.h"

namespace {

class McpInteraction final : public UserInteraction {
   public:
    using Ask = std::function<QJsonValue(const QString&, bool, const QJsonArray*, const QJsonObject&)>;
    McpInteraction(QJsonObject parameters, std::function<void(const QJsonObject&)> notify, Ask ask = {}, bool allowEmbeddedDownloadPage = false)
        : m_parameters(std::move(parameters)), m_notify(std::move(notify)), m_ask(std::move(ask)), m_allowEmbeddedDownloadPage(allowEmbeddedDownloadPage)
    {}

    bool supportsEmbeddedDownloadPage() const override { return m_allowEmbeddedDownloadPage; }
    void status(const QString& message) override { send("status", QJsonObject{ { "message", message } }); }
    void deviceCode(const QString& url, const QString& code, int expiresIn) override
    {
        send("device_code", QJsonObject{ { "url", url }, { "code", code }, { "expiresIn", expiresIn } });
    }
    std::optional<QString> input(const QString& prompt, bool secret) override
    {
        const auto key = secret ? "password" : "username";
        if (m_parameters.contains(key))
            return m_parameters.value(key).toString();
        const auto answer = m_ask ? m_ask(prompt, secret, nullptr, {}) : QJsonValue();
        return answer.isString() ? std::optional<QString>(answer.toString()) : std::nullopt;
    }
    std::optional<QString> inputWithContext(const QString& prompt, const QJsonObject& context) override
    {
        const auto answer = m_ask ? m_ask(prompt, false, nullptr, context) : QJsonValue();
        return answer.isString() ? std::optional<QString>(answer.toString()) : std::nullopt;
    }
    std::optional<int> select(const QString& prompt, const QJsonArray& choices) override
    {
        return selectWithContext(prompt, choices, {});
    }
    std::optional<int> selectWithContext(const QString& prompt, const QJsonArray& choices, const QJsonObject& context) override
    {
        const auto answer = m_ask ? m_ask(prompt, false, &choices, context) : QJsonValue();
        return answer.isDouble() ? std::optional<int>(answer.toInt()) : std::nullopt;
    }

   private:
    void send(const QString& kind, QJsonObject data)
    {
        data.insert("kind", kind);
        m_notify(data);
    }

    QJsonObject m_parameters;
    std::function<void(const QJsonObject&)> m_notify;
    Ask m_ask;
    bool m_allowEmbeddedDownloadPage = false;
};

QJsonObject objectSchema(QJsonObject properties, QJsonArray required = {})
{
    QJsonObject schema{ { "type", "object" }, { "properties", properties }, { "additionalProperties", false } };
    if (!required.isEmpty())
        schema.insert("required", required);
    return schema;
}

QString toolNameForOperation(const QString& operation)
{
    QString tool = operation;
    tool.replace('-', '_');
    tool.replace('.', '_');
    return QStringLiteral("lunalauncher_") + tool;
}

bool isHighPriorityRead(const QString& operation)
{
    static const QSet<QString> operations{
        "runtime.info", "startup.status", "runtime.memory", "instance.list", "instance.info", "account.list", "settings.list",
    };
    return operations.contains(operation);
}

QString conflictKeyFor(const QString& operation, const QJsonObject& arguments)
{
    const auto reference = arguments.value(operation == "instance.world.copy-to" ? "targetInstance" : "instance").toString();
    if (!reference.isEmpty()) {
        const auto model = LauncherApiModel::InstanceObject::resolve(reference);
        return "instance:" + (model ? LauncherApiModel::InstanceObject::referenceFor(model.get()) : reference);
    }
    if (operation.startsWith("account.")) return "account:" + arguments.value("account").toString();
    if (operation.startsWith("settings.") || operation.startsWith("language.")) return "launcher-settings";
    if (operation.startsWith("multiplayer.")) return "multiplayer:" + arguments.value("backend").toString();
    return "global";
}

bool isControlOperation(const QString& operation)
{
    if (operation.startsWith("neo.task.")) return true;
    static const QSet<QString> operations{
        "task.list", "task.status", "task.cancel", "aria2.downloads", "api.describe", "event.poll", "event.subscriptions",
        "event.unsubscribe", "server.console.command", "server.console.write", "server.console.resize",
    };
    return operations.contains(operation);
}

bool allowsNotification(const QString& method)
{
    // These are JSON-RPC/MCP notifications by definition and therefore do
    // not have a response or an id to correlate.
    return method == "notifications/initialized" || method == "notifications/cancelled";
}

}  // namespace

McpServer::McpServer(QObject* parent) : QObject(parent), m_service()
{
    m_backgroundPool.setMaxThreadCount(4);
    connect(&AsyncTaskRuntime::instance(), &AsyncTaskRuntime::taskChanged, this, [this](const QJsonObject& snapshot) {
        if (m_disconnected) return;
        // The runtime signal is shared. Re-read the snapshot with this
        // connection's permissions, including any owner-only interaction.
        const auto result = AsyncTaskRuntime::instance().status(snapshot.value("taskId").toString(), m_service.sessionId());
        if (result.value("ok").toBool())
            writeMessage({ { "jsonrpc", "2.0" }, { "method", "launcher/event" },
                           { "params", QJsonObject{ { "kind", "task" }, { "task", result.value("data") } } } });
    });
}

McpServer::~McpServer()
{
    // Explicit shutdown (rather than transport EOF) may precede QObject's
    // automatic signal disconnection and destruction of the child socket.
    m_disconnected = true;
    if (m_socket) disconnect(m_socket, nullptr, this, nullptr);
    disconnect(&AsyncTaskRuntime::instance(), nullptr, this, nullptr);
    m_service.disconnectSession();
}

namespace {
QString classicEndpoint(const QString& instanceId)
{
#ifdef Q_OS_ANDROID
    const auto files = qEnvironmentVariable("LUNA_ANDROID_FILES");
    if (!files.isEmpty())
        return QDir(files).filePath(QStringLiteral("luna-mcp.sock"));
#endif
    const auto name = instanceId + QStringLiteral("-neo-v1");
#ifdef Q_OS_WIN
    return name;
#else
    return QDir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation)).filePath(name);
#endif
}

void watchStdin(QObject* owner, std::function<void(const QByteArray&)> receive, std::function<void()> closed)
{
#ifdef Q_OS_WIN
    auto notifier = new QTimer(owner);
#else
    auto notifier = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, owner);
#endif
    auto read = [receive, closed, notifier] {
        const auto eof = [&] {
#ifdef Q_OS_WIN
            notifier->stop();
#else
            notifier->setEnabled(false);
#endif
            closed();
        };
        char buffer[65536];
#ifdef Q_OS_WIN
        DWORD available = 0, count = 0;
        const auto input = GetStdHandle(STD_INPUT_HANDLE);
        if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) {
            eof();
            return;
        }
        if (!available)
            return;
        if (!ReadFile(input, buffer, qMin<DWORD>(available, sizeof(buffer)), &count, nullptr) || !count) {
            eof();
            return;
        }
#else
        const auto count = ::read(STDIN_FILENO, buffer, sizeof(buffer));
        if (count < 0 && (errno == EINTR || errno == EAGAIN))
            return;
        if (count <= 0) {
            eof();
            return;
        }
#endif
        receive(QByteArray(buffer, static_cast<int>(count)));
    };
#ifdef Q_OS_WIN
    QObject::connect(notifier, &QTimer::timeout, owner, read);
    notifier->start(20);
    // The first frame may already follow the resume byte. PeekNamedPipe
    // is nonblocking, and consumeInput queues dispatch on the event loop.
    QTimer::singleShot(0, owner, read);
#else
    QObject::connect(notifier, &QSocketNotifier::activated, owner, read);
#endif
}
} // namespace

bool McpServer::attachToClassic(const QString& instanceId, QObject* owner)
{
    auto socket = new QLocalSocket(owner);
    // LocalPeer acquires the profile lock before the host initializes its
    // models. A simultaneous second launch must not race the listener.
    const auto endpoint = classicEndpoint(instanceId);
    QElapsedTimer elapsed;
    elapsed.start();
    for (;;) {
        socket->connectToServer(endpoint);
        if (socket->waitForConnected(500)) break;
        if (elapsed.elapsed() >= 5000) {
            delete socket;
            return false;
        }
        socket->abort();
        QThread::msleep(50);
    }
    const auto forward = [socket] {
        const auto data = socket->readAll();
        fwrite(data.constData(), 1, data.size(), stdout);
        fflush(stdout);
    };
    connect(socket, &QLocalSocket::readyRead, socket, forward);
    if (socket->bytesAvailable()) forward();
    connect(socket, &QLocalSocket::disconnected, owner, &QCoreApplication::quit, Qt::QueuedConnection);
    watchStdin(socket, [socket](const QByteArray& data) { socket->write(data); }, [socket] { socket->disconnectFromServer(); });
    return true;
}

QLocalServer* McpServer::listenForNeoUi(const QString& instanceId, Application* owner)
{
    auto listener = new QLocalServer(owner);
    listener->setSocketOptions(QLocalServer::UserAccessOption);
    const auto endpoint = classicEndpoint(instanceId);
#ifdef Q_OS_UNIX
    // Only the host holding the profile's LocalPeer lock calls this.
    QLocalServer::removeServer(endpoint);
#endif
    if (!listener->listen(endpoint)) {
        qWarning() << "Could not listen for Neo UI:" << listener->errorString();
        delete listener;
        return nullptr;
    }
    connect(listener, &QLocalServer::newConnection, listener, [listener, owner] {
        while (auto* socket = listener->nextPendingConnection()) {
            auto* session = owner->createMcpSession();
            socket->setParent(session);
            session->m_socket = socket;
            session->start();
        }
    });
    return listener;
}

void McpServer::start()
{
    if (m_socket) {
        auto read = [this] { consumeInput(m_socket->readAll()); };
        connect(m_socket, &QLocalSocket::readyRead, this, read);
        connect(m_socket, &QLocalSocket::disconnected, this, &McpServer::disconnectInput);
        if (m_socket->state() != QLocalSocket::ConnectedState) {
            disconnectInput();
            return;
        }
        read();
    } else {
        watchStdin(this, [this](const QByteArray& bytes) { consumeInput(bytes); }, [this] { disconnectInput(); });
#ifdef Q_OS_WIN
        if (QCoreApplication::arguments().contains("--print-startup-context")) {
            // Give already queued stdin work priority, then use the remaining
            // WebView initialization time for the bounded watcher batches.
            QTimer::singleShot(0, this, [this] {
                if (!m_disconnected && !m_activeService && !m_completedWrites && m_input.isEmpty())
                    LauncherApiStreams::prepareInstanceChanges(this);
            });
        }
#endif
    }
    auto streams = new QTimer(this);
    connect(streams, &QTimer::timeout, this, [this] {
        if (m_disconnected) return;
        for (const auto& batch : m_service.streamNotifications())
            writeMessage({ { "jsonrpc", "2.0" }, { "method", "launcher/stream" }, { "params", batch } });
    });
    streams->start(50);
}

void McpServer::consumeInput(const QByteArray& bytes)
{
    if (m_disconnected) return;
    m_input.append(bytes);
    constexpr qsizetype maxMessageSize = 4 * 1024 * 1024;
    qsizetype newline;
    while ((newline = m_input.indexOf('\n')) >= 0) {
        const auto line = m_input.left(newline);
        m_input.remove(0, newline + 1);
        if (m_discardingLine) {
            m_discardingLine = false;
            continue;
        }
        if (line.size() > maxMessageSize) {
            writeError(QJsonValue(), -32600, QStringLiteral("Request exceeds 4 MiB."));
            continue;
        }
        // Queue all complete frames before invoking a handler. Long operations
        // run nested Qt loops, which must also receive replies and cancellation.
        QTimer::singleShot(0, this, [this, line] {
            if (m_disconnected)
                return;
            QJsonParseError parseError;
            const auto document = QJsonDocument::fromJson(line, &parseError);
            if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
                writeError(QJsonValue(), -32700, QStringLiteral("Parse error"));
                return;
            }
            // Nested API event loops can dispatch controls and EOF before
            // the original handler returns. Retain this session for all frames.
            ++m_dispatchDepth;
            const auto unwind = qScopeGuard([this] {
                --m_dispatchDepth;
                if (m_disconnected && !m_dispatchDepth) finishSession();
            });
            handleMessage(document.object());
        });
    }
    if (m_input.size() > maxMessageSize) {
        if (!m_discardingLine)
            writeError(QJsonValue(), -32600, QStringLiteral("Request exceeds 4 MiB."));
        m_input.clear();
        m_discardingLine = true;
    }
}

void McpServer::disconnectInput()
{
    if (m_disconnected) return;
    m_disconnected = true;
    m_cancelled = true;
    m_pending.clear();
    m_input.clear();
    m_backgroundPool.clear();
    if (m_interactionLoop) m_interactionLoop->quit();
    if (!m_socket) emit stdioClosed();
    // Release subscriptions, locks and interaction ownership now, not at
    // deleteLater(): the active API call may itself be waiting on this input.
    m_service.disconnectSession();
    if (m_activeService) m_activeService->cancelCurrent();
    if (!m_dispatchDepth) finishSession();
}

void McpServer::finishSession()
{
    // A pool destructor waits synchronously. Let outstanding read-only jobs
    // drain without blocking unrelated connections on the launcher thread.
    if (m_backgroundPool.activeThreadCount() > 0) {
        QTimer::singleShot(25, this, &McpServer::finishSession);
        return;
    }
    deleteLater();
}

void McpServer::handleMessage(const QJsonObject& request)
{
    const auto id = request.value("id");
    const auto method = request.value("method").toString();
    const auto parameters = request.value("params").toObject();
    if (request.value("jsonrpc") != "2.0" || method.isEmpty() ||
        (!id.isUndefined() && !id.isString() && !id.isDouble()) ||
        (request.contains("params") && !request.value("params").isObject())) {
        writeError(QJsonValue(), -32600, QStringLiteral("Invalid JSON-RPC request."));
        return;
    }
    if (id.isUndefined() && !allowsNotification(method)) {
        // A notification cannot be matched to a response.  Rejecting it
        // before dispatch prevents an untracked mutation from changing state
        // after the caller has already moved on to another view/request.
        writeError(QJsonValue(), -32600, QStringLiteral("Requests must include a non-null id."));
        return;
    }
    if (method == "initialize") {
        writeResult(
            id, QJsonObject{
                    { "protocolVersion", "2025-06-18" },
                    { "capabilities", QJsonObject{ { "tools", QJsonObject{ { "listChanged", false } } }, { "logging", QJsonObject() } } },
                    { "serverInfo", QJsonObject{ { "name", "lunalauncher" }, { "version", QCoreApplication::applicationVersion() } } } });
        return;
    }
    if (method == "notifications/initialized")
        return;
    if (method == "notifications/cancelled") {
        if (m_activeService && parameters.value("requestId") == m_activeRequestId) {
            m_cancelled = true;
            if (m_interactionLoop)
                m_interactionLoop->quit();
            m_activeService->cancelCurrent();
        }
        return;
    }
    if (id.isUndefined())
        return;
    if (method == "launcher/catalog") {
        writeResult(id, QJsonObject{ { "apiVersion", 1 }, { "operations", m_service.describe() } });
        return;
    }
    if (method == "launcher/respond") {
        if (!m_interactionLoop || parameters.value("interactionId").toString() != m_interactionId) {
            writeError(id, -32602, QStringLiteral("No matching pending interaction."));
            return;
        }
        const auto answer = parameters.value("value");
        const auto cancel = parameters.value("cancel").toBool();
        if (!cancel && ((m_choiceCount < 0 && !answer.isString()) ||
                        (m_choiceCount >= 0 && (!answer.isDouble() || answer.toDouble() != answer.toInt(-1) ||
                                               answer.toInt(-1) < 0 || answer.toInt() >= m_choiceCount)))) {
            writeError(id, -32602, QStringLiteral("Expected text or a valid zero-based choice index."));
            return;
        }
        if (!cancel && m_choiceCount >= 0 && m_choiceOptions.at(answer.toInt()).toObject().value("disabled").toBool()) {
            writeError(id, -32602, tr("The selected version did not pass validation."));
            return;
        }
        m_interactionAnswer = cancel ? QJsonValue() : answer;
        auto loop = m_interactionLoop;
        m_interactionLoop = nullptr;
        writeResult(id, QJsonObject{ { "accepted", true } });
        loop->quit();
        return;
    }
    if (method == "launcher/execute") {
        if (!parameters.value("operation").isString() ||
            (parameters.contains("parameters") && !parameters.value("parameters").isObject())) {
            writeError(id, -32602, QStringLiteral("Expected operation and parameters object."));
            return;
        }
        if (parameters.value("operation").toString() == "scheduler.status") {
            writeResult(id, QJsonObject{ { "ok", true }, { "data", schedulerStatus() } });
            return;
        }
        executeOperation(id, parameters.value("operation").toString(), parameters.value("parameters").toObject(),
                         parameters.value("_meta").toObject(), true);
        return;
    }
    if (method == "ping") {
        writeResult(id, QJsonObject());
        return;
    }
    if (method == "logging/setLevel") {
        writeResult(id, QJsonObject());
        return;
    }
    if (method == "tools/list") {
        writeResult(id, QJsonObject{ { "tools", tools() } });
        return;
    }
    if (method == "resources/list") {
        writeResult(id, QJsonObject{ { "resources", QJsonArray() } });
        return;
    }
    if (method == "prompts/list") {
        writeResult(id, QJsonObject{ { "prompts", QJsonArray() } });
        return;
    }
    if (method == "tools/call") {
        const auto name = parameters.value("name").toString();
        const auto arguments = parameters.value("arguments").toObject();
        QString operation;
        if (operation.isEmpty()) {
            for (const auto& metadata : m_service.describe()) {
                const auto candidate = metadata.toObject();
                if (toolNameForOperation(candidate.value("name").toString()) == name) {
                    operation = candidate.value("name").toString();
                    break;
                }
            }
        }
        if (operation.isEmpty()) {
            writeError(id, -32602, QStringLiteral("Unknown tool: %1").arg(name));
            return;
        }
        executeOperation(id, operation, arguments, parameters.value("_meta").toObject(), false);
        return;
    }
    if (!id.isUndefined())
        writeError(id, -32601, QStringLiteral("Method not found"));
}

void McpServer::executeOperation(const QJsonValue& id, const QString& operation, const QJsonObject& arguments,
                                 const QJsonObject& metadata, bool native)
{
    if (auto work = m_service.prepareBackgroundOperation(operation, arguments)) {
        auto watcher = new QFutureWatcher<QJsonObject>(this);
        connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, id, native] {
            if (!m_disconnected)
                writeOperationResult(id, watcher->result(), native);
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run(&m_backgroundPool, std::move(work)));
        return;
    }
    if (isControlOperation(operation)) {
        runWrite(id, operation, arguments, metadata, native, true);
        return;
    }
    enqueueOperation(id, operation, arguments, metadata, native);
}

void McpServer::enqueueOperation(const QJsonValue& id, const QString& operation, const QJsonObject& arguments,
                                 const QJsonObject& metadata, bool native)
{
    // Keep read-only snapshots available while an interactive operation is
    // waiting for input, but never defer another mutation behind it.  A
    // deferred write can outlive the UI state that initiated it and execute
    // unexpectedly after the user answers or cancels the active operation.
    if (m_activeService && !isHighPriorityRead(operation)) {
        writeError(id, -32000, QStringLiteral("Another launcher operation is already running. Task controls remain available."));
        return;
    }
    m_pending.enqueue({ id, operation, arguments, metadata, native, isHighPriorityRead(operation), conflictKeyFor(operation, arguments) });
    startNext();
}

void McpServer::runWrite(const QJsonValue& id, const QString& operation, const QJsonObject& arguments,
                         const QJsonObject& metadata, bool native, bool control)
{
    if (m_activeService && (!control || id == m_activeRequestId)) {
        writeError(id, -32000, QStringLiteral("Another launcher operation is already running. Task controls remain available."));
        return;
    }
    const auto taskBefore = m_service.latestTaskId();
    const std::function<void(const QJsonObject&)> notify = [this, id, native, progressToken = metadata.value("progressToken"), progress = 0](const QJsonObject& event) mutable {
        if (native) {
            auto params = event;
            params.insert("requestId", id);
            writeMessage({ { "jsonrpc", "2.0" }, { "method", "launcher/event" }, { "params", params } });
        } else if (!progressToken.isUndefined()) {
            const auto message = QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact));
            const QJsonObject params{ { "progressToken", progressToken }, { "progress", ++progress }, { "message", message } };
            writeMessage({ { "jsonrpc", "2.0" }, { "method", "notifications/progress" }, { "params", params } });
        } else {
            const QJsonObject params{ { "level", "info" }, { "logger", "lunalauncher" }, { "data", event } };
            writeMessage({ { "jsonrpc", "2.0" }, { "method", "notifications/message" }, { "params", params } });
        }
    };
    McpInteraction::Ask ask;
    if (native)
        ask = [this](const QString& prompt, bool secret, const QJsonArray* choices, const QJsonObject& context) { return requestInteraction(prompt, secret, choices, context); };
    McpInteraction interaction(arguments, notify, ask, native);
    const bool ownsRequest = !m_activeService;
    if (ownsRequest) {
        m_activeService = &m_service;
        m_activeRequestId = id;
        m_cancelled = false;
    }
    QTimer progressTimer;
    if (native && !control) {
        connect(&progressTimer, &QTimer::timeout, &progressTimer, [this, &interaction, notify, last = QJsonObject()]() mutable {
            if (m_disconnected) return;
            const auto state = m_service.execute("task.status", {}, interaction);
            if (state.value("ok").toBool() && state != last) {
                last = state;
                notify({ { "kind", "task" }, { "data", state.value("data") } });
            }
        });
        progressTimer.start(100);
    }
    QElapsedTimer operationTimer;
    operationTimer.start();
    const auto result = m_service.execute(operation, arguments, interaction);
    if (StartupDiagnostics::enabled() && (isHighPriorityRead(operation) || operation == "instance.changes.subscribe"))
        qInfo() << "[Startup][API]" << operation << "ms" << operationTimer.elapsed();
    progressTimer.stop();
    // The progress timer can miss the final `finished` signal because the
    // synchronous operation returns immediately after its task completes.
    // Send one terminal snapshot for the task created by this request so
    // alternate UIs can close their task center deterministically.
    if (native && !control && m_service.latestTaskId() != taskBefore) {
        const auto finalTask = m_service.latestTaskSnapshot();
        if (!finalTask.isEmpty()) notify({ { "kind", "task" }, { "data", finalTask } });
    }
    if (ownsRequest) {
        m_activeService = nullptr;
        m_activeRequestId = QJsonValue();
    }
    writeOperationResult(id, result, native);
    if (!control) {
        m_writeActive = false;
        m_activeWriteKey.clear();
        ++m_completedWrites;
        startNext();
    }
}

void McpServer::startNext()
{
    if (m_disconnected || m_writeActive) return;
    int index = -1;
    for (int i = 0; i < m_pending.size(); ++i) {
        if (m_pending.at(i).highPriority) { index = i; break; }
    }
    if (index < 0 && !m_pending.isEmpty()) index = 0;
    if (index < 0) return;
    const auto request = m_pending.takeAt(index);
    m_writeActive = true;
    m_activeWriteKey = request.conflictKey;
    runWrite(request.id, request.operation, request.arguments, request.metadata, request.native, false);
}

QJsonObject McpServer::schedulerStatus() const
{
    QJsonArray high;
    for (const auto& operation : { "runtime.info", "startup.status", "runtime.memory", "instance.list", "instance.info", "account.list", "settings.list" })
        high.append(operation);
    return QJsonObject{
        { "mode", "async-runtime-compat" },
        { "readLanes", 0 },
        { "activeReads", 0 },
        { "writeActive", m_writeActive },
        { "queued", m_pending.size() },
        { "completedReads", 0 },
        { "completedWrites", m_completedWrites },
        { "pendingReads", 0 },
        { "pendingWrites", m_pending.size() },
        { "activeWriteKey", m_activeWriteKey },
        { "highPriority", high },
        { "conflictPolicy", "AsyncTaskRuntime owns long-running work. This lane only serializes short compatibility requests." },
    };
}

QJsonValue McpServer::requestInteraction(const QString& prompt, bool secret, const QJsonArray* choices, const QJsonObject& context)
{
    if (m_cancelled || m_disconnected)
        return {};
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    m_interactionLoop = &loop;
    m_interactionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_choiceCount = choices ? choices->size() : -1;
    m_choiceOptions = choices ? *choices : QJsonArray{};
    m_interactionAnswer = QJsonValue();
    QJsonObject event{ { "requestId", m_activeRequestId }, { "kind", "input" }, { "interactionId", m_interactionId },
                       { "prompt", prompt }, { "secret", secret }, { "expiresIn", 300 } };
    if (choices)
        event.insert("choices", *choices);
    if (!context.isEmpty()) event.insert("context", context);
    writeMessage({ { "jsonrpc", "2.0" }, { "method", "launcher/event" }, { "params", event } });
    timeout.start(300000);
    if (m_interactionLoop && !m_disconnected && !m_cancelled) loop.exec();
    m_interactionLoop = nullptr;
    m_interactionId.clear();
    const auto answer = m_cancelled ? QJsonValue() : m_interactionAnswer;
    m_interactionAnswer = QJsonValue();
    return answer;
}

void McpServer::writeMessage(const QJsonObject& message)
{
    if (m_disconnected) return;
    if (m_socket) {
        m_socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
        return;
    }
    QTextStream(stdout) << QJsonDocument(message).toJson(QJsonDocument::Compact) << Qt::endl;
}

void McpServer::writeResult(const QJsonValue& id, const QJsonValue& result)
{
    writeMessage(QJsonObject{ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } });
}

void McpServer::writeOperationResult(const QJsonValue& id, const QJsonObject& result, bool native)
{
    // Preserve the complete failure envelope for launcher/execute, including
    // top-level errorCode. Protocol errors alone use JSON-RPC's error member.
    if (native) {
        writeResult(id, result);
        return;
    }
    const auto text = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact));
    QJsonObject response{ { "content", QJsonArray{ QJsonObject{ { "type", "text" }, { "text", text } } } },
                          { "structuredContent", result }, { "isError", !result.value("ok").toBool() } };
    if (!result.value("ok").toBool() && result.contains("errorCode"))
        response.insert("errorCode", result.value("errorCode"));
    writeResult(id, response);
}

void McpServer::writeError(const QJsonValue& id, int code, const QString& message)
{
    writeMessage(QJsonObject{ { "jsonrpc", "2.0" }, { "id", id }, { "error", QJsonObject{ { "code", code }, { "message", message } } } });
}

QJsonArray McpServer::tools() const
{
    QJsonArray result;
    for (const auto& value : m_service.describe()) {
        const auto operation = value.toObject();
        auto input = operation.value("inputSchema").toObject();
        if (input.isEmpty()) input = objectSchema({});
        result.append(QJsonObject{ { "name", toolNameForOperation(operation.value("name").toString()) },
            { "description", operation.value("description") }, { "inputSchema", input } });
    }
    return result;
}
