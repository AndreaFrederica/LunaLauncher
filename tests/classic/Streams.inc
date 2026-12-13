// SPDX-License-Identifier: GPL-3.0-only
#include "api/AsyncTaskRuntime.h"
#include "minecraft/online/YukariConnect.h"

namespace StreamFixture {
struct Client : UserInteraction {
    LauncherApi api;
    void status(const QString&) override {}
    void deviceCode(const QString&, const QString&, int) override {}
    std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
    std::optional<int> select(const QString&, const QJsonArray&) override { return std::nullopt; }
    QString subscribe(const QString& operation, const QJsonObject& params)
    {
        return api.execute(operation, params, *this).value("data").toObject().value("subscriptionId").toString();
    }
    QJsonObject poll(const QString& id, int after = 0)
    {
        return api.execute("event.poll", { { "subscriptionId", id }, { "after", after } }, *this);
    }
    QJsonArray events(const QString& id, int after = 0)
    {
        return poll(id, after).value("data").toObject().value("events").toArray();
    }
    bool remove(const QString& id)
    {
        return api.execute("event.unsubscribe", { { "subscriptionId", id } }, *this).value("data").toObject().value("removed").toBool();
    }
};
#ifndef Q_MOC_RUN
struct Message {
    using Type = void (YukariConnect::*)(const QString&);
    friend Type get(Message);
};
template<Message::Type M> struct Inject {
    friend Message::Type get(Message) { return M; }
};
template struct Inject<&YukariConnect::handleWebSocketMessage>;
#endif
}

void ClassicWorkflowTest::independentStreamClients()
{
    StreamFixture::Client a, b;
    const QString key = QUuid::createUuid().toString();
    const QJsonObject filter{ { "taskId", key } };
    const auto first = a.subscribe("neo.task.subscribe", filter);
    const auto second = b.subscribe("neo.task.subscribe", filter);
    QVERIFY(!first.isEmpty() && !second.isEmpty() && first != second);
    QVERIFY(!b.poll(first).value("ok").toBool());
    QVERIFY(!a.remove(second));
    auto& runtime = AsyncTaskRuntime::instance();
    runtime.taskChanged({ { "taskId", key }, { "state", "running" } });
    QCOMPARE(a.api.streamNotifications().size(), 1);
    QVERIFY(a.api.streamNotifications().isEmpty());
    QCOMPARE(a.events(first).size(), 1);
    QVERIFY(a.events(first, 1).isEmpty());
    QVERIFY(a.remove(first));
    runtime.taskChanged({ { "taskId", key }, { "state", "succeeded" } });
    const auto events = b.events(second);
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(1).toObject().value("sequence").toInt(), 2);
    QCOMPARE(b.events(second, 1).size(), 1);
    QVERIFY(a.api.streamNotifications().isEmpty());
    QCOMPARE(b.api.streamNotifications().size(), 1);
    QVERIFY(b.remove(second));
}

void ClassicWorkflowTest::multiplayerBufferedStream()
{
    StreamFixture::Client client;
    auto& service = YukariConnect::instance();
    auto log = [&](const QString& message) {
        const QJsonObject packet{ { "command", "get_log_response" }, { "data", QJsonObject{ { "logMessage", message } } } };
        (service.*get(StreamFixture::Message{}))(QString::fromUtf8(QJsonDocument(packet).toJson(QJsonDocument::Compact)));
    };
    log("first\r\n第二行");
    const auto id = client.subscribe("multiplayer.log.subscribe", { { "backend", "yukari" } });
    QVERIFY(!id.isEmpty());
    const auto initial = client.events(id);
    QCOMPARE(initial.size(), 1);
    QVERIFY(initial.first().toObject().value("text").toString().endsWith("first\n第二行"));
    log("third");
    service.availabilityChanged(false);
    const auto delta = client.events(id, 1);
    QCOMPARE(delta.size(), 2);
    QCOMPARE(delta.first().toObject().value("kind").toString(), QStringLiteral("multiplayer.log.data"));
    QCOMPARE(delta.first().toObject().value("text").toString(), QStringLiteral("third\n"));
    QCOMPARE(delta.last().toObject().value("kind").toString(), QStringLiteral("multiplayer.log.availability"));
    QCOMPARE(delta.last().toObject().value("available"), QJsonValue(false));
    QVERIFY(client.remove(id));
    log("after unsubscribe");
    QVERIFY(client.api.streamNotifications().isEmpty());
    QVERIFY(!client.poll(id).value("ok").toBool());
}
#include "launch/LaunchTask.h"
#include "minecraft/launch/ScanModFolders.h"

void ClassicWorkflowTest::scanModFoldersOnce()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    MinecraftInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    struct Host : LaunchTask {
        explicit Host(BaseInstance* instance) : LaunchTask(instance) {}
    } host(&instance);
    ScanModFolders step(&host);
    // The step is isolated from the launch scheduler: no JVM is started.
    disconnect(&step, nullptr, &host, nullptr);
    QSignalSpy finished(&step, &Task::finished);
    auto loaders = instance.loaderModList();
    auto cores = instance.coreModList();
    auto nils = instance.nilModList();
    QVERIFY(loaders && cores && nils);
    const auto idle = [&] { return !loaders->isUpdating() && !cores->isUpdating() && !nils->isUpdating(); };
    QTRY_VERIFY(idle());
    for (int round = 1; round <= 2; ++round) {
        if (round == 2) {
            loaders->update();
            cores->update();
            nils->update();
        }
        step.start();
        QTRY_COMPARE(finished.size(), round);
        QVERIFY(step.wasSuccessful());
        QTRY_VERIFY(idle());
        loaders->updateFinished();
        cores->updateFinished();
        nils->updateFinished();
        QCOMPARE(finished.size(), round);
    }
}
