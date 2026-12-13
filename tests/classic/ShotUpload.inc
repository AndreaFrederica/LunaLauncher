// SPDX-License-Identifier: GPL-3.0-only
// Include at file scope in ClassicWorkflow_test.cpp, after the normal includes.
#include <QEvent>
#include <QFileSystemModel>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QPointer>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <functional>
#include "net/NetJob.h"
#include "net/Request.h"
#include "ui/dialogs/ProgressDialog.h"

namespace ShotUpload {
struct ShowHook final : QObject {
    QWidget* page = nullptr;
    std::function<void(ProgressDialog*)> prepare;
    bool eventFilter(QObject* target, QEvent* event) override
    {
        if (event->type() == QEvent::Show) {
            auto* dialog = qobject_cast<ProgressDialog*>(target);
            if (dialog && dialog->parentWidget() == page)
                prepare(dialog);
        }
        return false;
    }
};

struct LocalNetwork final : QNetworkAccessManager {
    QUrl base;
    int posts = 0;
    bool valid = true;
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& input, QIODevice* body) override
    {
        const auto url = input.url();
        const bool allowed = op == PostOperation && (url == base.resolved(QUrl("image")) || url == base.resolved(QUrl("album")));
        valid &= allowed;
        ++posts;
        QNetworkRequest local(input);
        local.setUrl(allowed ? url : base.resolved(QUrl("blocked")));
        local.setRawHeader("Authorization", "Client-ID synthetic");
        local.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        return QNetworkAccessManager::createRequest(op, local, body);
    }
};

// One request per connection. Withhold a complete response until the model catches up.
struct Server final : QTcpServer {
    QByteArray red, blue, seen, response;
    QPointer<QTcpSocket> pending;
    int albums = 0;
    bool valid = true;
    Server()
    {
        setProxy(QNetworkProxy::NoProxy);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes = QByteArray{}]() mutable {
                    bytes += socket->readAll();
                    const auto end = bytes.indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const auto headers = bytes.left(end).split('\n');
                    const auto header = [&](const QByteArray& name) {
                        for (const auto& line : headers)
                            if (line.toLower().startsWith(name + ':'))
                                return line.mid(name.size() + 1).trimmed();
                        return QByteArray{};
                    };
                    bool ok = false;
                    const int length = header("content-length").toInt(&ok);
                    if (!ok || length <= 0 || length > 1024 * 1024 || pending) {
                        valid = false;
                        socket->abort();
                        return;
                    }
                    const auto body = bytes.mid(end + 4);
                    if (body.size() < length)
                        return;
                    valid &= body.size() == length && header("authorization") == "Client-ID synthetic" && header("accept") == "application/json";
                    if (headers.first().startsWith("POST /3/image ")) {
                        const bool a = body.contains(red);
                        const QByteArray id = a ? "A" : "B";
                        valid &= a != body.contains(blue) && !seen.contains(id) && albums == 0
                                 && header("content-type").startsWith("multipart/form-data;")
                                 && body.contains("name=\"title\"\r\n\r\n" + id + "\r\n");
                        seen += id;
                        response = a ? R"({"success":true,"data":{"id":"A","link":"https://images.invalid/A.png","deletehash":"ha"}})"
                                     : R"({"success":true,"data":{"id":"B","link":"https://images.invalid/B.png","deletehash":"hb"}})";
                    } else {
                        ++albums;
                        const QByteArray prefix = "title=Minecraft%20Screenshots&privacy=hidden";
                        valid &= headers.first().startsWith("POST /3/album ") && (seen == "AB" || seen == "BA") && albums == 1
                                 && header("content-type") == "application/x-www-form-urlencoded"
                                 && (body == prefix + "&deletehashes=ha&deletehashes=hb" || body == prefix + "&deletehashes=hb&deletehashes=ha");
                        response = R"({"success":true,"data":{"id":"U04"}})";
                    }
                    pending = socket;
                });
            }
        });
    }
    void reply()
    {
        const QByteArray message = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                                   + QByteArray::number(response.size()) + "\r\n\r\n" + response;
        valid &= pending->write(message) == message.size();
        pending->disconnectFromHost();
        pending.clear();
    }
};
}  // namespace ShotUpload

// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::shotUploadWorkflow_data()
{
    QTest::addColumn<QString>("scenario");
    for (const char* name : { "refresh-single", "delete-queued", "delete-album-source", "cancel-single", "cancel-first", "cancel-album" })
        QTest::newRow(name) << QString::fromLatin1(name);
}

void ClassicWorkflowTest::shotUploadWorkflow()
{
    QFETCH(QString, scenario);
    if (QApplication::platformName() != "offscreen" && QApplication::platformName() != "minimal")
        QSKIP("Use an isolated Qt clipboard (QT_QPA_PLATFORM=offscreen)");
    const bool single = scenario.endsWith("-single");
    const bool albumGate = scenario == "delete-album-source" || scenario == "cancel-album";
    const bool cancel = scenario.startsWith("cancel-");
    const bool missing = scenario == "delete-queued";
    const bool refresh = scenario == "refresh-single";
    const QString sentinel = QStringLiteral("U04 unchanged");
    const QString link = single ? QStringLiteral("https://images.invalid/A.png") : QStringLiteral("https://imgur.com/a/U04");

    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto a = root.filePath("A.png"), b = root.filePath("B.png"), added = root.filePath("new.png");
    const auto save = [](const QString& path, Qt::GlobalColor color) {
        QImage image(64, 32, QImage::Format_RGB32);
        image.fill(color);
        return image.save(path);
    };
    QVERIFY(save(a, Qt::red) && save(b, Qt::blue));
    ShotUpload::Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QFile first(a), second(b);
    QVERIFY(first.open(QIODevice::ReadOnly) && second.open(QIODevice::ReadOnly));
    server.red = first.readAll();
    server.blue = second.readAll();
    first.close();
    second.close();
    QVERIFY(!server.red.isEmpty() && !server.blue.isEmpty() && server.red != server.blue);
    const auto network = makeShared<ShotUpload::LocalNetwork>();
    network->setProxy(QNetworkProxy::NoProxy);
    network->base = QUrl(QStringLiteral("http://127.0.0.1:%1/3/").arg(server.serverPort()));

    // Guard the original manager even if execWithTask's queued-start ordering changes.
    QTcpServer deny;
    deny.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(deny.listen(QHostAddress::LocalHost));
    QSignalSpy blocked(&deny, &QTcpServer::newConnection);
    connect(&deny, &QTcpServer::newConnection, &deny, [&] {
        while (auto* socket = deny.nextPendingConnection())
            socket->abort();
    });
    auto appNetwork = APPLICATION->network();
    const auto oldProxy = appNetwork->proxy();
    auto* settings = APPLICATION->settings();
    const auto retries = settings->get("NetworkRetryLimit"), manual = settings->get("NumberOfManualRetries");
    const auto concurrency = settings->get("NumberOfConcurrentDownloads"), backend = settings->get("DownloadBackend");
    const bool oldDialogs = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    auto* clipboard = QApplication::clipboard();
    const auto oldText = clipboard->text();
    const auto restore = qScopeGuard([&] {
        clipboard->setText(oldText);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, oldDialogs);
        settings->set("DownloadBackend", backend);
        settings->set("NumberOfConcurrentDownloads", concurrency);
        settings->set("NumberOfManualRetries", manual);
        settings->set("NetworkRetryLimit", retries);
        appNetwork->setProxy(oldProxy);
    });
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    settings->set("NetworkRetryLimit", 0);
    settings->set("NumberOfManualRetries", 0);
    settings->set("NumberOfConcurrentDownloads", 1);
    settings->set("DownloadBackend", 0);
    const QNetworkProxy sink(QNetworkProxy::HttpProxy, "127.0.0.1", deny.serverPort());
    appNetwork->setProxy(sink);
    QVERIFY(appNetwork->proxy() == sink);
    QCOMPARE(settings->get("NumberOfConcurrentDownloads").toInt(), 1);
    clipboard->setText(sentinel);
    QCOMPARE(clipboard->text(), sentinel);

    ScreenshotsPage page(root.path());
    page.openedImpl();
    auto* list = page.findChild<QListView*>("listView");
    auto* upload = page.findChild<QAction*>("actionUpload");
    auto* remove = page.findChild<QAction*>("actionDelete");
    QVERIFY(list && list->selectionModel() && upload && remove && page.apply());
    const auto indexFor = [&](const QString& path) {
        for (int i = 0; i < list->model()->rowCount(list->rootIndex()); ++i) {
            const auto idx = list->model()->index(i, 0, list->rootIndex());
            if (idx.data(QFileSystemModel::FilePathRole).toString() == path)
                return idx;
        }
        return QModelIndex{};
    };
    const auto preview = [&](Qt::GlobalColor color) {
        const auto icon = qvariant_cast<QIcon>(indexFor(b).data(Qt::DecorationRole));
        const auto image = icon.pixmap(QSize(256, 256), 1.0).toImage();
        return image.size() == QSize(256, 256) && image.pixelColor(128, 128) == QColor(color);
    };
    QTRY_VERIFY(indexFor(a).isValid() && indexFor(b).isValid());
    if (refresh) {
        QTRY_VERIFY_WITH_TIMEOUT(preview(Qt::blue), 10000);
    }
    auto* selection = list->selectionModel();
    selection->setCurrentIndex(indexFor(a), QItemSelectionModel::ClearAndSelect);
    if (!single)
        selection->select(indexFor(b), QItemSelectionModel::Select);
    QCOMPARE(selection->selectedIndexes().size(), single ? 1 : 2);
    QVERIFY(upload->isEnabled());

    int confirmations = 0, notices = 0, shows = 0, images = 0, albums = 0;
    int succeeded = 0, failed = 0, aborted = 0, finished = 0, requestAborts = 0;
    int requestSuccesses = 0;
    QStringList requestErrors;
    QString deleted, error;
    bool mutated = false, observed = false, clicked = false;
    QPointer<ProgressDialog> progress;
    QPointer<Task> task;
    ShotUpload::ShowHook hook;
    hook.page = &page;
    hook.prepare = [&](ProgressDialog* dialog) {
        if (++shows != 1 || !dialog->getTask()) {
            error = "Unexpected progress dialog or missing root task";
            return;
        }
        progress = dialog;
        task = dialog->getTask();
        connect(task.data(), &Task::succeeded, &hook, [&] { ++succeeded; });
        connect(task.data(), &Task::failed, &hook, [&] { ++failed; });
        connect(task.data(), &Task::aborted, &hook, [&] { ++aborted; });
        connect(task.data(), &Task::finished, &hook, [&] { ++finished; });
        QList<Task*> queue{ task.data() };
        while (!queue.isEmpty()) {
            auto* node = queue.takeFirst();
            if (node->getState() != Task::State::Inactive)
                error = "Task started before loopback routing";
            if (auto* job = qobject_cast<NetJob*>(node))
                job->setAskRetry(false);
            if (auto* request = qobject_cast<Net::Request*>(node)) {
                const auto endpoint = request->url().fileName();
                if ((endpoint != "image" && endpoint != "album") || request->url() != QUrl(BuildConfig.IMGUR_BASE_URL + endpoint))
                    error = "Unexpected upload endpoint";
                const bool album = endpoint == "album";
                if (album)
                    ++albums;
                else
                    ++images;
                request->setUrl(network->base.resolved(QUrl(album ? "album" : "image")));
                request->setNetwork(network);
                connect(request, &Task::succeeded, &hook, [&] { ++requestSuccesses; });
                connect(request, &Task::aborted, &hook, [&] { ++requestAborts; });
                connect(request, &Task::failed, &hook, [&](const QString& reason) { requestErrors.append(reason); });
            }
            queue.append(node->getSubTasks());
        }
        if (images != (single ? 1 : 2) || albums != (single ? 0 : 1) || page.apply())
            error = "Wrong upload graph or inactive page guard";
    };
    qApp->installEventFilter(&hook);
    const auto unhook = qScopeGuard([&] { qApp->removeEventFilter(&hook); });

    // Both exec() and show() messages are children of the page. Never use a QtTest
    // early return in the nested loop: record the cause, then unwind the dialogs.
    QTimer driver, deadline;
    connect(&deadline, &QTimer::timeout, &hook, [&] {
        if (error.isEmpty())
            error = "Timed out waiting for upload, watcher, or terminal dialog";
    });
    connect(&driver, &QTimer::timeout, &hook, [&] {
        if (!error.isEmpty()) {
            if (task && task->isRunning())
                task->abort();
            for (auto* dialog : page.findChildren<QDialog*>())
                if (dialog->isVisible())
                    dialog->reject();
            return;
        }
        for (auto* box : page.findChildren<QMessageBox*>()) {
            if (!box->isVisible())
                continue;
            if (box->windowTitle() == ScreenshotsPage::tr("Confirm Upload")) {
                if (++confirmations != 1 || box->icon() != QMessageBox::Warning || !box->button(QMessageBox::Yes)
                    || !box->button(QMessageBox::No) || box->defaultButton() != box->button(QMessageBox::No)
                    || appNetwork->proxy() != sink || (!single && !box->text().contains('2'))) {
                    error = "Invalid upload confirmation or proxy guard";
                    box->reject();
                    return;
                }
                box->button(QMessageBox::Yes)->click();
                return;
            }
            ++notices;
            const auto title = cancel ? ScreenshotsPage::tr("Screenshots upload aborted")
                                      : missing ? ScreenshotsPage::tr("Failed to upload screenshots!") : ScreenshotsPage::tr("Upload finished");
            if (box->windowTitle() != title || box->icon() != (missing ? QMessageBox::Critical : QMessageBox::Information)
                || !box->button(QMessageBox::Ok) || (!cancel && !missing && (!box->text().contains(link) || page.apply()))) {
                error = "Unexpected terminal notice, link or page guard";
                box->reject();
                return;
            }
            box->button(QMessageBox::Ok)->click();
            return;
        }
        if (!server.pending || observed)
            return;
        if (!task || !task->isRunning() || !progress || !progress->isVisible() || page.apply() || finished || clipboard->text() != sentinel
            || !server.valid || !network->valid || server.pending->state() != QAbstractSocket::ConnectedState) {
            error = "Invalid POST or premature completion while holding response";
            return;
        }
        if (albumGate && !server.albums) {
            server.reply();
            return;
        }
        if (!mutated) {
            mutated = true;
            if (missing)
                deleted = server.seen == "A" ? b : a; // Delete the unopened, queued file, not the active multipart device.
            if (scenario == "delete-album-source")
                deleted = a;
            if ((!deleted.isEmpty() && !QFile::remove(deleted)) || !save(added, Qt::green) || (refresh && !save(b, Qt::magenta)))
                error = "Temporary screenshot mutation failed";
            return;
        }
        if (!indexFor(added).isValid() || (!deleted.isEmpty() && indexFor(deleted).isValid()) || (refresh && !preview(Qt::magenta)))
            return;
        selection->setCurrentIndex(indexFor(added), QItemSelectionModel::ClearAndSelect);
        observed = true;
        if (page.apply() || selection->selectedIndexes() != QModelIndexList{ indexFor(added) }) {
            error = "Refresh lost the new selection or released apply()";
            return;
        }
        if (cancel) {
            auto* button = progress->findChild<QPushButton*>("skipButton");
            if (!button || !button->isVisible() || !button->isEnabled()) {
                error = "No usable cancel button";
                return;
            }
            clicked = true;
            button->click();
        } else {
            server.reply();
        }
    });
    deadline.start(15000);
    driver.start(15);
    upload->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(notices || !error.isEmpty(), 2000);
    if (cancel && error.isEmpty()) {
        QTRY_VERIFY_WITH_TIMEOUT(server.pending && server.pending->state() == QAbstractSocket::UnconnectedState, 3000);
    }
    driver.stop();
    deadline.stop();
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(observed && server.valid && network->valid && progress.isNull() && page.apply());
    QCOMPARE(blocked.count(), 0);
    QCOMPARE(confirmations, 1);
    QCOMPARE(shows, 1);
    QCOMPARE(notices, 1);
    for (auto* box : page.findChildren<QMessageBox*>())
        QVERIFY(!box->isVisible());
    QCOMPARE(finished, 1);
    QCOMPARE(succeeded, int(!cancel && !missing));
    QCOMPARE(failed, int(missing));
    QCOMPARE(aborted, int(cancel));
    QCOMPARE(clicked, cancel);
    QCOMPARE(requestSuccesses, (albumGate ? 3 : 1) - int(cancel));
    QCOMPARE(requestAborts, int(cancel));
    QCOMPARE(requestErrors.size(), int(missing));
    if (missing)
        QVERIFY(requestErrors.first().contains(QFileInfo(deleted).fileName()));
    QCOMPARE(server.seen.size(), albumGate ? 2 : 1);
    if (single)
        QCOMPARE(server.seen, QByteArray("A"));
    QCOMPARE(server.albums, int(albumGate));
    QCOMPARE(network->posts, albumGate ? 3 : 1);
    QCOMPARE(clipboard->text(), cancel || missing ? sentinel : link);
    QCOMPARE(list->model()->rowCount(list->rootIndex()), deleted.isEmpty() ? 3 : 2);
    for (const auto& path : { a, b, added }) {
        QCOMPARE(QFileInfo::exists(path), path != deleted);
        QCOMPARE(indexFor(path).isValid(), path != deleted);
    }
    QCOMPARE(selection->selectedIndexes(), QModelIndexList{ indexFor(added) });
    QVERIFY(upload->isEnabled() && remove->isEnabled());
}
