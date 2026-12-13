// SPDX-License-Identifier: GPL-3.0-only
// Include after classic/Skin.inc for SkinLoopback and skinFixturePng.
#include <QApplication>
#include <QEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include "Application.h"
#include "BuildConfig.h"
#include "minecraft/skins/SkinList.h"
#include "net/Request.h"
#include "ui/dialogs/ProgressDialog.h"
#include "ui/dialogs/skins/SkinManageDialog.h"

namespace SkinUsernameFixture {
// Check the URLs produced by both RPC continuations before replacing the
// transport destination. Never forward a remote URL, headers or request body.
struct LocalNetwork final : QNetworkAccessManager {
    QUrl base;
    QList<QUrl> expected, seen;
    QStringList routes;
    bool valid = true;

    QNetworkReply* createRequest(Operation op, const QNetworkRequest& input, QIODevice* body) override
    {
        const auto index = seen.size();
        seen.append(input.url());
        const bool allowed = op == GetOperation && !body && index < expected.size() && input.url() == expected.at(index) &&
                             !input.hasRawHeader("Authorization") && !input.hasRawHeader("Cookie");
        valid &= allowed;
        QNetworkRequest local(base.resolved(QUrl(allowed ? routes.at(index) : QStringLiteral("/blocked"))));
        local.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        local.setTransferTimeout(3000);
        return QNetworkAccessManager::createRequest(GetOperation, local, nullptr);
    }
};

// ProgressDialog queues start() before exec(). Route all three still-inactive
// children on Show, without substituting any URL, result or parser in the job.
struct RouteOnShow final : QObject {
    SkinManageDialog* owner = nullptr;
    shared_qobject_ptr<LocalNetwork> network;
    int shows = 0;
    bool valid = true;
    bool eventFilter(QObject* target, QEvent* event) override
    {
        if (event->type() != QEvent::Show)
            return false;
        auto* progress = qobject_cast<ProgressDialog*>(target);
        if (!progress || progress->parentWidget() != owner)
            return false;
        ++shows;
        QTimer::singleShot(10000, progress, [this, progress] {
            valid = false;
            if (auto* task = progress->getTask(); task && task->isRunning())
                task->abort();
            progress->reject();
        });
        auto* job = progress->getTask();
        const auto tasks = job ? job->getSubTasks() : QList<Task*>{};
        valid &= tasks.size() == 3;
        for (auto* task : tasks) {
            auto* request = qobject_cast<Net::Request*>(task);
            valid &= request && request->getState() == Task::State::Inactive;
            if (request)
                request->setNetwork(network);
        }
        return false;
    }
};

inline QByteArray profile(const QString& uuid, const QString& user, const QUrl& texture, const QString& model)
{
    const QJsonObject skin{ { "url", texture.toString() }, { "metadata", QJsonObject{ { "model", model } } } };
    const QJsonObject textures{ { "textures", QJsonObject{ { "SKIN", skin } } } };
    const auto payload = QJsonDocument(textures).toJson(QJsonDocument::Compact).toBase64();
    const QJsonObject property{ { "name", "textures" }, { "value", QString::fromLatin1(payload) } };
    return QJsonDocument(QJsonObject{ { "id", uuid }, { "name", user }, { "properties", QJsonArray{ property } } })
        .toJson(QJsonDocument::Compact);
}
}  // namespace SkinUsernameFixture

void ClassicWorkflowTest::skinUsernameImport_data()
{
    QTest::addColumn<QString>("scenario");
    QTest::newRow("same-name-legacy") << QStringLiteral("duplicate");
    QTest::newRow("not-png") << QStringLiteral("text");
    QTest::newRow("truncated-png") << QStringLiteral("truncated");
    QTest::newRow("wrong-dimensions") << QStringLiteral("size");
    QTest::newRow("missing-uuid") << QStringLiteral("lookup");
    QTest::newRow("empty-uuid") << QStringLiteral("empty-id");
    QTest::newRow("malformed-profile") << QStringLiteral("invalid-profile");
    QTest::newRow("missing-textures") << QStringLiteral("profile");
}

void ClassicWorkflowTest::skinUsernameImport()
{
    QFETCH(QString, scenario);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    SkinLoopback loop;
    QVERIFY(loop.listen());
    loop.status = 404;
    const auto user = QStringLiteral("N06Fixture");
    const auto uuid = QStringLiteral("0123456789ab4def8123456789abcdef");
    const QUrl lookup("https://api.minecraftservices.com/minecraft/profile/lookup/name/N06Fixture");
    const QUrl session(QStringLiteral("https://sessionserver.mojang.com/session/minecraft/profile/") + uuid);
    const auto full = skinFixturePng(Qt::red);
    const auto legacy = skinFixturePng(Qt::blue, 32);
    QVERIFY(full.size() > 33 && !legacy.isEmpty());
    const auto first = loop.url("/first.png");
    const auto second = loop.url("/second.png");
    loop.images["/uuid"] = QJsonDocument(QJsonObject{ { "id", uuid }, { "name", user } }).toJson();
    loop.images["/profile"] = SkinUsernameFixture::profile(uuid, user, first, "slim");
    loop.images[first.path()] = full;

    auto* settings = APPLICATION->settings();
    const auto dir = settings->get("SkinsDir");
    const auto backend = settings->get("DownloadBackend");
    const auto aria = settings->get("Aria2Enabled");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto key = (BuildConfig.LAUNCHER_ENVNAME + "_DISABLE_GLVULKAN").toUtf8();
    const auto oldGL = qgetenv(key.constData());
    const auto restore = qScopeGuard([&] {
        network->setProxy(proxy);
        settings->set("SkinsDir", dir);
        settings->set("DownloadBackend", backend);
        settings->set("Aria2Enabled", aria);
        settings->set("NetworkRetryLimit", retries);
        if (oldGL.isNull())
            qunsetenv(key.constData());
        else
            qputenv(key.constData(), oldGL);
    });
    // Fail closed if a request bypasses the Show hook: this proxy rejects CONNECT.
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", loop.server.serverPort()));
    QVERIFY(qputenv(key.constData(), "1"));
    QVERIFY(settings->set("SkinsDir", root.path()));
    QVERIFY(settings->set("DownloadBackend", 0));
    QVERIFY(settings->set("Aria2Enabled", false));
    QVERIFY(settings->set("NetworkRetryLimit", 0));
    QCOMPARE(QDir(settings->get("SkinsDir").toString()).canonicalPath(), QDir(root.path()).canonicalPath());

    const auto account = MinecraftAccount::createOffline("N06Local");
    const auto read = [&](const QString& name) {
        QFile file(root.filePath(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    const bool duplicate = scenario == "duplicate";
    const auto checkLibrary = [&](SkinList& list, bool two) {
        QCOMPARE(list.rowCount(), two ? 2 : 1);
        const auto* original = list.skin(user);
        QVERIFY(original);
        QCOMPARE(original->getURL(), first.toString());
        QCOMPARE(original->getModel(), SkinModel::SLIM);
        QCOMPARE(original->getTexture().pixelColor(8, 8), QColor(Qt::red));
        QCOMPARE(read(user + ".png"), full);
        QStringList files{ user + ".png" };
        if (two) {
            const auto* copy = list.skin(user + "1");
            QVERIFY(copy);
            QCOMPARE(copy->getURL(), second.toString());
            QCOMPARE(copy->getModel(), SkinModel::CLASSIC);
            QCOMPARE(copy->getTexture().size(), QSize(64, 64));
            QCOMPARE(copy->getTexture().pixelColor(8, 8), QColor(Qt::blue));
            QCOMPARE(read(user + "1.png"), legacy);
            files << user + "1.png";
        }
        QCOMPARE(QDir(root.path()).entryList({ "*.png" }, QDir::Files, QDir::Name), files);
    };
    {
        SkinManageDialog dialog(nullptr, account);
        auto* view = dialog.findChild<QListView*>("listView");
        auto* list = view ? qobject_cast<SkinList*>(view->model()) : nullptr;
        auto* input = dialog.findChild<QLineEdit*>("urlLine");
        auto* button = dialog.findChild<QPushButton*>("userBtn");
        QVERIFY(list && input && button && button->isEnabled());
        QCOMPARE(QDir(list->getDir()).canonicalPath(), QDir(root.path()).canonicalPath());
        list->stopWatching();
        QCOMPARE(list->rowCount(), 0);
        const auto local = makeShared<SkinUsernameFixture::LocalNetwork>();
        local->setProxy(QNetworkProxy::NoProxy);
        local->base = loop.url("/");
        local->expected = { lookup, session, first };
        local->routes = { "/uuid", "/profile", first.path() };
        SkinUsernameFixture::RouteOnShow hook;
        hook.owner = &dialog;
        hook.network = local;
        qApp->installEventFilter(&hook);
        const auto unhook = qScopeGuard([&] { qApp->removeEventFilter(&hook); });
        input->setText("   ");
        button->click();
        QCOMPARE(hook.shows, 0);
        QVERIFY(loop.received.isEmpty());
        const auto typed = "  " + user + "  ";
        input->setText(typed);
        button->click();
        QCOMPARE(hook.shows, 1);
        QVERIFY(hook.valid && local->valid && loop.valid);
        QCOMPARE(local->seen, local->expected);
        QVERIFY(input->text().isEmpty());
        QVERIFY(!dialog.findChild<QMessageBox*>());
        checkLibrary(*list, false);
        const auto index = read("index.json");
        QCOMPARE(QJsonDocument::fromJson(index).object().value("skins").toArray().size(), 1);

        // Reuse the name but change the profile response and the texture URL.
        local->expected << lookup;
        local->routes << "/uuid";
        if (scenario == "lookup" || scenario == "empty-id") {
            loop.images["/uuid"] = scenario == "lookup" ? "{}" : R"({"id":""})";
        } else {
            local->expected << session;
            local->routes << "/profile";
            if (scenario == "profile") {
                loop.images["/profile"] = QJsonDocument(QJsonObject{ { "id", uuid }, { "name", user }, { "properties", QJsonArray{} } }).toJson();
            } else if (scenario == "invalid-profile") {
                loop.images["/profile"] = loop.images["/uuid"];
            } else {
                local->expected << second;
                local->routes << second.path();
                loop.images["/profile"] = SkinUsernameFixture::profile(uuid, user, second, "classic");
                auto& bytes = loop.images[second.path()];
                if (duplicate)
                    bytes = legacy;
                else if (scenario == "text")
                    bytes = "not a PNG";
                else if (scenario == "truncated")
                    bytes = full.left(33);  // PNG signature and IHDR, no pixel data
                else
                    bytes = skinFixturePng(Qt::green, 48);
                QVERIFY(!bytes.isEmpty());
            }
        }
        QSignalSpy resets(list, &QAbstractItemModel::modelReset);
        QSignalSpy changes(list, &QAbstractItemModel::dataChanged);
        input->setText(typed);
        button->click();
        QCOMPARE(hook.shows, 2);
        QVERIFY(hook.valid && local->valid && loop.valid);
        QCOMPARE(local->seen, local->expected);
        QCOMPARE(loop.received.size(), local->routes.size());
        for (qsizetype i = 0; i < loop.received.size(); ++i) {
            const auto& message = loop.received.at(i);
            QCOMPARE(message.method, QByteArray("GET"));
            QCOMPARE(message.path, local->routes.at(i));
            QVERIFY(message.body.isEmpty() && !message.headers.contains("authorization"));
        }
        auto* error = dialog.findChild<QMessageBox*>();
        if (duplicate) {
            QVERIFY(!error && input->text().isEmpty());
            QVERIFY(changes.count() > 0);
            QCOMPARE(QJsonDocument::fromJson(read("index.json")).object().value("skins").toArray().size(), 2);
        } else {
            QCOMPARE(input->text(), typed);
            QVERIFY(error && error->isVisible());
            QCOMPARE(error->icon(), QMessageBox::Critical);
            QCOMPARE(error->windowTitle(), SkinManageDialog::tr("Download user skin"));
            QVERIFY(error->text().contains(user));
            if (scenario == "lookup")
                QVERIFY(error->text().contains("'id' is missing"));
            else if (scenario == "empty-id")
                QVERIFY(error->text().contains(SkinManageDialog::tr("user id is empty")));
            else if (scenario == "invalid-profile")
                QVERIFY(error->text().contains("'properties' is missing"));
            else if (scenario == "profile")
                QVERIFY(error->text().contains(SkinManageDialog::tr("No skin available for this player.")));
            else
                QVERIFY(error->text().contains(SkinList::tr("Skin images must be 64x64 or 64x32 pixel PNG files.")));
            error->accept();
            QCOMPARE(resets.count(), 0);
            QCOMPARE(changes.count(), 0);
            QCOMPARE(read("index.json"), index);
        }
        checkLibrary(*list, duplicate);
    }
    SkinList reopened(nullptr, root.path(), account);
    reopened.stopWatching();
    checkLibrary(reopened, duplicate);
    QVERIFY(account->accountData()->minecraftProfile.skin.url.isEmpty());
    QVERIFY(account->accountData()->minecraftProfile.skin.data.isEmpty());
}
