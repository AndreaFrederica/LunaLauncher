#include "ui/widgets/VersionSelectWidget.h"
// SPDX-License-Identifier: GPL-3.0-only
#include "ApplicationMessage.h"
#include <QListView>
#include <QUrl>
#include "modplatform/ModApiMirror.h"
#include "modplatform/modrinth/ModrinthAPI.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/pages/modplatform/modrinth/ModrinthModel.h"
#include "ui/pages/modplatform/modrinth/ModrinthPage.h"

// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::protocolModrinthPaths()
{
    const auto parse = [](const QString& text) { return ModrinthAPI::getModpackIdFromUrl(QUrl(text)); };
    QCOMPARE(parse("modrinth://MODPACK/P07_A-1/"), QStringLiteral("P07_A-1"));
    QCOMPARE(parse("modrinth://modpack/%41bc"), QStringLiteral("Abc"));
    for (const auto& text : QStringList{ "modrinth://modpack/", "modrinth://modpack//abc", "modrinth://modpack/a%2Fb",
                                          "modrinth://modpack/a%20b", "modrinth://modpack/a.b", "modrinth://mod/not-a-pack",
                                          "modrinth://modpack/a/version/1", "https://modrinth.com/modpack/abc" })
        QVERIFY2(parse(text).isEmpty(), qPrintable(text));
}

void ClassicWorkflowTest::protocolModrinthWorkflow()
{
    // A local HTTP proxy answers only the synthetic Modrinth host. Never forward CONNECT or dispatch an OS URL.
    QStringList hits, errors;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString base = QStringLiteral("http://p07.invalid/v2");
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                const auto data = socket->property("request").toByteArray() + socket->readAll();
                socket->setProperty("request", data);
                if (!data.contains("\r\n\r\n") || socket->property("handled").toBool())
                    return;
                socket->setProperty("handled", true);
                const auto line = data.split('\n').first().split(' ');
                const auto url = QUrl::fromEncoded(line.value(1));
                if (line.value(0) != "GET" || url.host() != "p07.invalid") {
                    socket->abort();
                    return;
                }
                const auto path = url.path();
                hits.append(path);
                if (path == "/v2/project/pending" || path == "/v2/project/cancel")
                    return; // release only through real NetJob cancellation
                QByteArray body;
                if (path == "/v2/tag/category") {
                    body = "[]";
                } else if (path == "/v2/search") {
                    body = R"({"hits":[{"project_id":"plain","title":"Plain","project_type":"modpack"}]})";
                } else if (path == "/v2/project/broken") {
                    body = "{"; // HTTP success with JSON failure: no failed network action
                } else if (path == "/v2/project/first" || path == "/v2/project/next" || path == "/v2/project/retry" || path == "/v2/project/peer") {
                    const auto id = path.section('/', -1);
                    body = QJsonDocument(QJsonObject{ { "id", id }, { "slug", id }, { "title", "Pack " + id },
                                                     { "project_type", "modpack" }, { "status", "approved" } }).toJson();
                } else if (path.endsWith("/version")) {
                    const auto id = path.section('/', -2, -2);
                    const QJsonObject file{ { "filename", "fixture.mrpack" }, { "primary", true }, { "size", 10 },
                        { "url", base + "/never-download.mrpack" }, { "hashes", QJsonObject{ { "sha1", QString(40, 'a') } } } };
                    const QJsonObject version{ { "id", "v-" + id }, { "project_id", id }, { "name", "P07" },
                        { "version_number", "1" }, { "version_type", "release" }, { "date_published", "2026-01-01T00:00:00Z" },
                        { "game_versions", QJsonArray{ "1.21.1" } }, { "loaders", QJsonArray{ "fabric" } }, { "files", QJsonArray{ file } } };
                    body = QJsonDocument(QJsonArray{ version }).toJson();
                } else {
                    socket->abort();
                    return;
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });
    auto* settings = APPLICATION->settings();
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    QVariantMap saved;
    for (const auto& key : QStringList{ "ModrinthMirror", "ModrinthMirrorURL", "NetworkRetryLimit", "DownloadBackend",
                                       "ShowNewsBar", "NewInstanceGeometry", "MainWindowState" })
        saved.insert(key, settings->get(key));
    const auto restore = qScopeGuard([&] {
        for (auto it = saved.cbegin(); it != saved.cend(); ++it)
            settings->set(it.key(), it.value());
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", server.serverPort()));
    settings->set("ModrinthMirror", int(ModApiMirror::Custom));
    settings->set("ModrinthMirrorURL", base);
    settings->set("NetworkRetryLimit", 0);
    settings->set("DownloadBackend", 0);
    settings->set("ShowNewsBar", false);
    QCOMPARE(ModApiMirror::modrinthBaseUrl(), base);
    QTimer dismiss;
    connect(&dismiss, &QTimer::timeout, &dismiss, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            if (box->text().contains(QDir::tempPath()) && box->standardButtons() == QMessageBox::Ok) {
                box->accept();
                return;
            }
            // The unrelated version picker cannot reach its public catalog through our isolated proxy.
            if (box->text() == "List update failed:\nProxy connection closed prematurely" &&
                qobject_cast<VersionSelectWidget*>(box->parentWidget())) {
                box->reject();
                return;
            }
            errors.append(box->text());
            box->reject();
        }
    });
    dismiss.start(10);
    auto& window = *APPLICATION->showMainWindow();
    const auto hideWindow = qScopeGuard([&] { window.hide(); });
    // Exercise the same MainWindow entry as positional URLs and peer messages, not the OS association.
    int visits = 0;
    bool expectDialog = true;
    QTimer inspect;
    connect(&inspect, &QTimer::timeout, &window, [&] {
        auto* dialog = qobject_cast<NewInstanceDialog*>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        inspect.stop();
        const auto reject = qScopeGuard([&] { dialog->reject(); });
        QVERIFY(expectDialog);
        ++visits;
        auto* page = dialog->findChild<ModrinthPage*>();
        QVERIFY(page && page->isVisible());
        const QString expected = visits == 1 ? QStringLiteral("first") : QStringLiteral("peer");
        QCOMPARE(page->getSerachTerm(), "#" + expected);
        auto* view = page->findChild<QListView*>("packView");
        auto* versions = page->findChild<QComboBox*>("versionSelectionBox");
        auto* model = page->findChild<Modrinth::ModpackListModel*>();
        auto* name = dialog->findChild<QLineEdit*>("instNameTextBox");
        QVERIFY(view && versions && model && name && view->model() == model);
        const auto selected = [&](const QString& id) {
            return model->rowCount({}) == 1 && view->currentIndex() == model->index(0, 0)
                && view->selectionModel()->isSelected(view->currentIndex()) && page->getCurrent()
                && page->getCurrent()->addonId.toString() == id && versions->count() == 1
                && versions->currentData().toString() == "v-" + id && name->placeholderText() == "Pack " + id;
        };
        const auto search = [&](const QString& term) {
            page->setSearchTerm(term);
            return QMetaObject::invokeMethod(page, "triggerSearch", Qt::DirectConnection);
        };
        QTRY_VERIFY_WITH_TIMEOUT(selected(expected), 6000);
        if (visits == 2) {
            QCOMPARE(hits.count("/v2/project/peer"), 1);
            return;
        }
        QCOMPARE(hits.count("/v2/project/first"), 1);
        QVERIFY(!hits.contains("/v2/search"));
        QVERIFY(search("#pending"));
        QTRY_VERIFY_WITH_TIMEOUT(hits.contains("/v2/project/pending"), 5000);
        auto old = model->activeSearchJob();
        QVERIFY(old);
        QSignalSpy replaced(old.get(), &Task::aborted);
        QVERIFY(search("#next"));
        QTRY_VERIFY_WITH_TIMEOUT(selected("next"), 6000);
        QCOMPARE(replaced.count(), 1);
        QCOMPARE(hits.count("/v2/project/next"), 1);
        QVERIFY(search("plain"));
        QTRY_VERIFY_WITH_TIMEOUT(hits.contains("/v2/search") && !model->hasActiveSearchJob() && model->rowCount({}) == 1, 5000);
        QVERIFY(!view->currentIndex().isValid() && !view->selectionModel()->hasSelection());
        QVERIFY(!hits.contains("/v2/project/plain") && versions->count() == 0 && name->placeholderText().isEmpty());
        QVERIFY(search("#cancel"));
        QTRY_VERIFY_WITH_TIMEOUT(hits.contains("/v2/project/cancel"), 5000);
        auto job = model->activeSearchJob();
        QVERIFY(job);
        QSignalSpy cancelled(job.get(), &Task::aborted);
        QVERIFY(job->abort());
        QTRY_COMPARE_WITH_TIMEOUT(cancelled.count(), 1, 5000);
        QVERIFY(!model->hasActiveSearchJob() && !model->canFetchMore({}) && model->rowCount({}) == 0);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(" | ")));
        QVERIFY(search("#broken"));
        QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, 5000);
        QVERIFY(errors.first().contains("network error", Qt::CaseInsensitive));
        QVERIFY(!model->hasActiveSearchJob() && model->rowCount({}) == 0 && !view->currentIndex().isValid());
        QVERIFY(search("#retry"));
        QTRY_VERIFY_WITH_TIMEOUT(selected("retry"), 6000);
        QCOMPARE(errors.size(), 1);
    });
    inspect.start(10);
    window.processURLs({ APPLICATION->normalizeImportUrl("modrinth://MODPACK/first/") });
    inspect.stop();
    QCOMPARE(visits, 1);
    QVERIFY(errors.size() == 1 && errors.first().contains("network error", Qt::CaseInsensitive));
    errors.clear();
    ApplicationMessage incoming;
    incoming.command = "import";
    incoming.args.insert("url", "modrinth://modpack/peer");
    const QByteArray payload = incoming.serialize();
    inspect.start(10);
    QVERIFY(QMetaObject::invokeMethod(APPLICATION, "messageReceived", Qt::DirectConnection, Q_ARG(QByteArray, payload)));
    inspect.stop();
    QCOMPARE(visits, 2);
    QVERIFY2(errors.isEmpty(), qPrintable(errors.join(" | ")));
    QVERIFY(!hits.contains("/v2/never-download.mrpack"));
    errors.clear();
    expectDialog = false;
    inspect.start(10);
    const auto before = hits;
    window.processURLs({ QUrl("modrinth://modpack/a/version/b") });
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors.first().contains("Unsupported Modrinth link"));
    inspect.stop();
    QCOMPARE(hits, before);
}
