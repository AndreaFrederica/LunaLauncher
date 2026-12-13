// SPDX-License-Identifier: GPL-3.0-only
// Include after classic/Skin.inc and classic/SkinUsername.inc.
#include "api/LauncherApi.h"
#include "cli/UserInteraction.h"
#include "minecraft/auth/AccountList.h"

void ClassicWorkflowTest::skinUsernameApiImport_data()
{
    QTest::addColumn<QString>("customName");
    QTest::addColumn<QString>("variant");
    QTest::newRow("username-default-slim") << QString() << QStringLiteral("slim");
    QTest::newRow("username-named-classic") << QStringLiteral("API Custom.PNG") << QStringLiteral("classic");
}

void ClassicWorkflowTest::skinUsernameApiImport()
{
    QFETCH(QString, customName);
    QFETCH(QString, variant);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    SkinLoopback loop;
    QVERIFY(loop.listen());
    loop.status = 404;
    const auto user = QStringLiteral("N06ApiFixture");
    const auto uuid = QStringLiteral("0123456789ab4def8123456789abcdef");
    const QUrl lookup("https://api.minecraftservices.com/minecraft/profile/lookup/name/N06ApiFixture");
    const QUrl session(QStringLiteral("https://sessionserver.mojang.com/session/minecraft/profile/") + uuid);
    const QUrl texture("https://textures.minecraft.net/texture/n06fixture");
    const auto png = skinFixturePng(Qt::cyan);
    QVERIFY(!png.isEmpty());
    loop.images["/uuid"] = QJsonDocument(QJsonObject{ { "id", uuid }, { "name", user } }).toJson();
    loop.images["/profile"] = SkinUsernameFixture::profile(uuid, user, texture, variant);
    loop.images["/skin.png"] = png;
    const auto local = makeShared<SkinUsernameFixture::LocalNetwork>();
    local->setProxy(QNetworkProxy::NoProxy);
    local->base = loop.url("/");
    local->expected = { lookup, session, texture };
    local->routes = { "/uuid", "/profile", "/skin.png" };

    auto* settings = APPLICATION->settings();
    const auto oldDir = settings->get("SkinsDir");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto restore = qScopeGuard([&] {
        network->setProxy(proxy);
        settings->set("NetworkRetryLimit", retries);
        settings->set("SkinsDir", oldDir);
    });
    // Fail closed if status dispatch changes: the loopback server refuses CONNECT.
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", loop.server.serverPort()));
    QVERIFY(settings->set("NetworkRetryLimit", 0));
    QVERIFY(settings->set("SkinsDir", root.path()));
    QCOMPARE(QDir(settings->get("SkinsDir").toString()).canonicalPath(), QDir(root.path()).canonicalPath());

    auto* accounts = APPLICATION->accounts();
    QVERIFY(accounts);
    const auto account = MinecraftAccount::createOffline("N06ApiLocal");
    const auto id = account->profileId();
    QCOMPARE(accounts->findAccountByProfileId(id), -1);
    accounts->addAccount(account);
    const auto removeAccount = qScopeGuard([&] {
        const int row = accounts->findAccountByProfileId(id);
        if (row >= 0 && accounts->at(row) == account)
            accounts->removeAccount(accounts->index(row, 0));
    });

    LauncherApi api;
    struct Interaction final : UserInteraction {
        std::function<void()> onStatus;
        void status(const QString&) override { onStatus(); }
        void deviceCode(const QString&, const QString&, int) override {}
        std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
        std::optional<int> select(const QString&, const QJsonArray&) override { return std::nullopt; }
    } interaction;
    // SequentialTask reports status before queuing its first child's start().
    // Route only the transport, not the URLs, parsers or results of the RPCs.
    int routed = 0;
    interaction.onStatus = [&] {
        auto* job = api.currentTask();
        if (!job || routed)
            return;
        const auto children = job->getSubTasks();
        QCOMPARE(children.size(), 3);
        for (auto* child : children) {
            auto* request = qobject_cast<Net::Request*>(child);
            QVERIFY(request);
            QCOMPARE(request->getState(), Task::State::Inactive);
            request->setNetwork(local);
            ++routed;
        }
    };
    QJsonObject params{ { "account", id }, { "username", "  " + user + "  " } };
    if (!customName.isEmpty())
        params.insert("name", customName);
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, &api, &LauncherApi::cancelCurrent);
    deadline.start(10000);
    const auto response = api.execute("account.skin.install", params, interaction);
    QVERIFY(deadline.isActive());
    deadline.stop();
    QVERIFY2(response.value("ok").toBool(), qPrintable(QString::fromUtf8(QJsonDocument(response).toJson())));
    QCOMPARE(routed, 3);
    QVERIFY(local->valid && loop.valid);
    QCOMPARE(local->seen, local->expected);
    QCOMPARE(loop.received.size(), local->routes.size());
    for (qsizetype i = 0; i < loop.received.size(); ++i) {
        const auto& message = loop.received.at(i);
        QCOMPARE(message.method, QByteArray("GET"));
        QCOMPARE(message.path, local->routes.at(i));
        QVERIFY(message.body.isEmpty() && !message.headers.contains("authorization") && !message.headers.contains("cookie"));
    }
    QVERIFY(!api.currentTask());
    const auto snapshot = api.latestTaskSnapshot();
    QVERIFY(snapshot.value("successful").toBool());
    const auto children = snapshot.value("children").toArray();
    QCOMPARE(children.size(), 3);
    for (const auto& child : children)
        QVERIFY(child.toObject().value("successful").toBool());

    const auto installed = response.value("data").toObject();
    const auto name = customName.isEmpty() ? user : QStringLiteral("API Custom");
    QVERIFY(installed.value("installed").toBool());
    QCOMPARE(installed.value("name").toString(), name);
    QFile file(installed.value("path").toString());
    QCOMPARE(QFileInfo(file).fileName(), name + ".png");
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QFileInfo(file).canonicalFilePath(), QFileInfo(root.filePath(name + ".png")).canonicalFilePath());
    QCOMPARE(file.readAll(), png);

    // Check persistence before list can rescan the directory and rebuild the index.
    QFile index(root.filePath("index.json"));
    QVERIFY(index.open(QIODevice::ReadOnly));
    const auto saved = QJsonDocument::fromJson(index.readAll()).object().value("skins").toArray();
    index.close();
    QCOMPARE(saved.size(), 1);
    const auto listed = api.execute("account.skin.list", { { "account", id } }, interaction);
    QVERIFY(listed.value("ok").toBool());
    const auto skins = listed.value("data").toArray();
    QCOMPARE(skins.size(), 1);
    for (const auto& entry : { saved.first().toObject(), skins.first().toObject() }) {
        QCOMPARE(entry.value("name").toString(), name);
        QCOMPARE(entry.value("model").toString(), variant.toUpper());
        QCOMPARE(entry.value("url").toString(), texture.toString());
    }
    const auto skin = skins.first().toObject();
    QCOMPARE(skin.value("path"), installed.value("path"));
    QCOMPARE(skin.value("selected"), QJsonValue(false));
    QVERIFY(account->accountData()->minecraftProfile.skin.url.isEmpty());
    QVERIFY(account->accountData()->minecraftProfile.skin.data.isEmpty());
}
