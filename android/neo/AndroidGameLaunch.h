// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "DeveloperMode.h"
#include "launch/LaunchStep.h"
#include "launch/LaunchTask.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/LaunchProfile.h"
#include "minecraft/launch/AuthenticationArguments.h"
#include "minecraft/PackProfile.h"
#include "minecraft/auth/AuthSession.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>
#include <QJniObject>
#include <QDateTime>

// Only the foreground host starts an Activity. Keep the session in memory and
// hand it directly to the private game process over a single-use local socket.
class AndroidGameLaunch final : public LaunchStep {
    AuthSessionPtr session;
    MinecraftTarget::Ptr target;
    QLocalServer server;
    QLocalSocket* peer = nullptr;
    QTimer deadline;
    int pid = -1;
    qint64 startedAt = 0;
    void onDisconnect(int retries = 4) {
        if (finished) return;
        // Minecraft may call System.exit directly. In that case JLI never returns.
        const int code = pid <= 0 ? -1 : QJniObject::callStaticMethod<jint>(
            "org/lunalauncher/neo/LauncherService", "gameExitCode", "(IJ)I", jint(pid), jlong(startedAt));
        if (code == -2 && retries > 0) {
            QTimer::singleShot(350, this, [this, retries] { onDisconnect(retries - 1); });
            return;
        }
        finish(code);
    }
    bool stopped = false;
    bool finished = false;
    void finish(int code, const QString& reason = {}) {
        if (finished) return;
        finished = true;
        deadline.stop();
        server.close();
        m_parent->setPid(-1);
        m_parent->setGameExitCode(code);
        m_parent->instance()->setMinecraftRunning(false);
        if (stopped) emitAborted();
        else if (code) emitFailed(reason.isEmpty() ? tr("Android game process exited (%1)").arg(code) : reason);
        else emitSucceeded();
    }
public:
    // The Android test button uses an offline identity, not a cache-only launch.
    static bool allowsDownloads(const AuthSessionPtr& auth) {
        if (auth->localYggdrasilFallback) return false;
        if (auth->launchMode != LaunchMode::Offline) return true;
        return DeveloperMode::isEnabled() && auth->player_name == QLatin1String(DeveloperMode::restrictedAccountName);
    }

    AndroidGameLaunch(LaunchTask* parent, AuthSessionPtr auth, MinecraftTarget::Ptr toJoin)
        : LaunchStep(parent), session(auth), target(toJoin) {}
    bool canAbort() const override { return true; }
    bool abort() override {
        stopped = true;
        if (peer) peer->disconnectFromServer();
        finish(-1);
        return true;
    }
    void executeTask() override { emit readyForLaunch(); }
    void proceed() override {
        auto* mc = dynamic_cast<MinecraftInstance*>(m_parent->instance());
        if (!mc || !mc->getPackProfile() || !mc->getPackProfile()->getProfile()) {
            finish(-1, tr("Missing Minecraft launch profile."));
            return;
        }
        const auto entry = mc->getMainClass();
        if (entry.isEmpty() || entry.startsWith('-') || entry.startsWith('@') || entry.contains(QChar::Null)) {
            finish(-1, tr("Missing or invalid Java main class."));
            return;
        }
        const auto authArgs = authenticationArguments(session);
        if ((session->unifiedPass || session->yggdrasil) && authArgs.isEmpty()) {
            finish(-1, tr("The required authentication agent is missing."));
            return;
        }
        const auto path = qEnvironmentVariable("LUNA_ANDROID_FILES") + "/game.sock";
        startedAt = QDateTime::currentMSecsSinceEpoch();
        if (!server.listen(path)) {
            finish(-1, tr("Another Android game is running or the game socket is unavailable."));
            return;
        }
        connect(&deadline, &QTimer::timeout, this, [this] { finish(-1, tr("Timed out opening Android game surface")); });
        deadline.start(90000);
        connect(&server, &QLocalServer::newConnection, this, [this, mc, entry, authArgs] {
            if (peer) { server.nextPendingConnection()->deleteLater(); return; }
            peer = server.nextPendingConnection();
            deadline.stop();
            const auto profile = mc->getPackProfile()->getProfile();
            QJsonArray majors;
            if (profile) {
                if (profile->recommendedJavaMajor() > 0)
                    majors.append(profile->recommendedJavaMajor());
                for (int major : profile->getCompatibleJavaMajors())
                    if (!majors.contains(major)) majors.append(major);
            }
            QJsonObject request{{"allowRuntimeDownload", allowsDownloads(session)},
                {"javaMajors", majors}, {"instance",mc->uuid().isEmpty() ? mc->id() : mc->uuid()}, {"directory",mc->gameRoot()}, {"main",entry},
                {"jvmArguments",QJsonArray::fromStringList(authArgs + mc->extraArguments())},
                {"classpath",QJsonArray::fromStringList(mc->getClassPath())},
                {"arguments",QJsonArray::fromStringList(mc->processMinecraftArgs(session, target))}};
            emit logLine("Android main class: " + entry, MessageLevel::Launcher);
            peer->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
            connect(peer, &QLocalSocket::disconnected, this, [this]{ onDisconnect(); });
            connect(peer, &QLocalSocket::readyRead, this, [this]{
                while (peer->canReadLine()) {
                    const auto msg = QJsonDocument::fromJson(peer->readLine()).object();
                    if (msg.contains("pid")) {
                        pid = msg["pid"].toInt();
                        m_parent->setPid(pid);
                        m_parent->instance()->setMinecraftRunning(true);
                        const int width = msg["surfaceWidth"].toInt();
                        const int height = msg["surfaceHeight"].toInt();
                        if (width > 0 && height > 0)
                            emit logLine(QStringLiteral("Android Surface: %1 x %2").arg(width).arg(height), MessageLevel::Launcher);
                        emit logLine("Android renderer: " + msg["renderer"].toString(), MessageLevel::Launcher);
                    }
                    if (msg.contains("exit")) { finish(msg["exit"].toInt(-1),msg["error"].toString()); return; }
                }
            });
        });
    }
};
