// SPDX-License-Identifier: GPL-3.0-only
// Include after classic/FTB.inc for FtbFixture::Access, Version and Blocked.
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrl>
#include <memory>
#include "Application.h"
#include "InstanceList.h"
#include "modplatform/ftb/FTBPackInstallTask.h"
#include "settings/SettingsObject.h"

#ifndef Q_MOC_RUN
namespace FtbFixture {
struct CreateResolved {
    using Type = void (FTB::PackInstallTask::*)();
    friend Type get(CreateResolved);
};
template struct Access<CreateResolved, &FTB::PackInstallTask::createInstance>;

// start() on this final class would contact the public catalog. Resume at
// the resolved manifest, leaving creation, transfers and staging intact.
struct ResolvedStart : Task {
    static void run(Task& wrapper, FTB::PackInstallTask& child)
    {
        wrapper.*(&ResolvedStart::m_state) = Task::State::Running;
        child.*(&ResolvedStart::m_state) = Task::State::Running;
        (child.*get(CreateResolved{}))();
    }
};
} // namespace FtbFixture
#endif

void ClassicWorkflowTest::ftbRetryLoopback_data()
{
    QTest::addColumn<QString>("fault");
    QTest::addColumn<int>("retryLimit");
    QTest::addColumn<int>("initialRequests");
    QTest::newRow("404-no-automatic-retry") << QString("missing") << 1 << 1;
    QTest::newRow("503-recovers-in-job") << QString("transient") << 1 << 2;
    QTest::newRow("503-exhausted") << QString("exhausted") << 1 << 2;
    QTest::newRow("sha1-mismatch") << QString("checksum") << 0 << 1;
    QTest::newRow("second-file-fails") << QString("second") << 0 << 1;
    QTest::newRow("blocked-copy-after-download") << QString("copy") << 0 << 1;
    QTest::newRow("cancel-in-flight") << QString("cancel") << 0 << 1;
}

void ClassicWorkflowTest::ftbRetryLoopback()
{
    QFETCH(QString, fault);
    QFETCH(int, retryLimit);
    QFETCH(int, initialRequests);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto* settings = APPLICATION->settings();
    const auto network = APPLICATION->network();
    const auto previousProxy = network->proxy();
    const auto backend = settings->get("DownloadBackend");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto manual = settings->get("NumberOfManualRetries");
    const auto concurrent = settings->get("NumberOfConcurrentDownloads");
    const auto restore = qScopeGuard([&] {
        settings->set("NumberOfConcurrentDownloads", concurrent);
        settings->set("NumberOfManualRetries", manual);
        settings->set("NetworkRetryLimit", retries);
        settings->set("DownloadBackend", backend);
        network->setProxy(previousProxy);
    });
    settings->set("DownloadBackend", 0);
    settings->set("NetworkRetryLimit", retryLimit);
    settings->set("NumberOfManualRetries", 0);
    settings->set("NumberOfConcurrentDownloads", 1);
    QCOMPARE(settings->get("DownloadBackend").toInt(), 0);
    QCOMPARE(settings->get("NetworkRetryLimit").toInt(), retryLimit);

    const QString store = root.filePath("instances");
    InstanceList instances(settings, store);
    const QString id = "P02FTB";
    const QString destination = QDir(store).filePath(id);
    const QDir staging(QDir(store).filePath(".tmp"));
    const auto entries = [&] { return staging.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot); };
    const auto read = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    const QByteArray good = QByteArray(32768, 'A') + QByteArray(32768, 'B');
    const QByteArray early("first-file");
    const QString relative = "/.minecraft/mods/fixture.jar";
    const QString firstRelative = "/.minecraft/mods/first.jar";
    const QString local = root.filePath("matched.jar");
    QStringList paths;
    bool retry = false, wireOk = true;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    // Only serve the two local GETs. Do not tunnel or forward proxy requests.
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", server.serverPort()));
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, &server, [&, socket, request = QByteArray{}]() mutable {
                request += socket->readAll();
                if (!request.contains("\r\n\r\n")) return;
                const auto line = request.left(request.indexOf('\r')).split(' ');
                const auto url = QUrl::fromEncoded(line.value(1));
                const QString path = url.path();
                paths.append(path);
                const bool first = path == "/first.jar";
                const bool allowed = line.value(0) == "GET" && (url == QUrl(path) || url == QUrl(base + path)) &&
                                     (path == "/fixture.jar" || (first && !retry && fault == "second"));
                wireOk &= allowed;
                const bool missing = !retry && !first && (fault == "missing" || fault == "second");
                const bool unavailable = !retry && (fault == "exhausted" || (fault == "transient" && paths.size() == 1));
                if (!allowed || missing || unavailable) {
                    socket->write(unavailable ? "HTTP/1.1 503 Service Unavailable\r\n" : "HTTP/1.1 404 Not Found\r\n");
                    socket->write("Connection: close\r\nContent-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                QByteArray bytes = first ? early : good;
                if (!retry && fault == "checksum") bytes[0] = 'X';
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(bytes.size()) + "\r\n\r\n");
                if (first) {
                    socket->write(bytes);
                    socket->disconnectFromHost();
                    return;
                }
                // Span multiple progress samples; leave the cancellation response incomplete.
                socket->write(bytes.left(16384));
                QTimer::singleShot(180, socket, [socket, bytes] { socket->write(bytes.mid(16384, 16384)); });
                QTimer::singleShot(360, socket, [socket, bytes] { socket->write(bytes.mid(32768, 16384)); });
                if (retry || fault != "cancel") {
                    QTimer::singleShot(540, socket, [socket, bytes] {
                        socket->write(bytes.mid(49152));
                        socket->disconnectFromHost();
                    });
                }
            });
        }
    });

    // Only the transient 503 should recover without a fresh staging task.
    for (int attempt = 0; attempt < (fault == "transient" ? 1 : 2); ++attempt) {
        retry = attempt != 0;
        const bool success = retry || fault == "transient";
        const bool cancel = !retry && fault == "cancel";
        const bool second = !retry && fault == "second";
        const bool streamed = success || cancel || fault == "checksum" || fault == "copy";
        paths.clear();
        QVERIFY(entries().isEmpty());
        QVERIFY(!QFileInfo::exists(destination));
        FTB::Modpack pack{};
        pack.id = 42;
        pack.name = id;
        auto* child = new FTB::PackInstallTask(pack, "1");
        child->setName(id);
        child->setIcon("default");
        child->setCopyTemplateDir(false);
        child->setDownloadGameFiles(false);
        QString stage;
        QByteArray beforeCleanup, firstBeforeCleanup;
        bool cleanAtTerminal = false, activeRate = false, intermediate = false;
        // Register first: the wrapper removes staging synchronously on failure.
        connect(child, &Task::failed, child, [&] {
            beforeCleanup = read(stage + relative);
            firstBeforeCleanup = read(stage + firstRelative);
        });
        std::unique_ptr<Task> task(instances.wrapInstanceTask(child, store));
        QCOMPARE(entries().size(), 1);
        stage = staging.filePath(entries().first());
        if (!success) {
            QFile marker(stage + "/discard-me");
            QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("old"), 3);
        }
        auto& version = child->*get(FtbFixture::Version{});
        version.id = 7;
        version.name = "1";
        FTB::VersionTarget game{};
        game.name = "minecraft";
        game.type = "game";
        game.version = "1.21.1";
        version.targets.append(game);
        const auto add = [&](const QString& leaf, const QByteArray& bytes, bool serverOnly = false) {
            FTB::VersionFile file{};
            file.name = leaf;
            file.path = "mods";
            file.url = base + "/" + leaf;
            file.sha1 = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex());
            file.size = static_cast<int>(bytes.size());
            file.serverOnly = serverOnly;
            version.files.append(file);
        };
        add("server.jar", early, true);
        if (second) add("first.jar", early);
        add("fixture.jar", good);
        if (fault == "copy") {
            BlockedMod mod{};
            mod.name = "matched.jar";
            mod.targetFolder = "mods";
            mod.localPath = local;
            mod.matched = true;
            child->*get(FtbFixture::Blocked{}) = { mod };
            if (retry) {
                QFile source(local);
                QVERIFY(source.open(QIODevice::WriteOnly));
                QCOMPARE(source.write("local"), 5);
            }
        }

        QSignalSpy childDone(child, &Task::finished), done(task.get(), &Task::finished);
        QSignalSpy failed(task.get(), &Task::failed), succeeded(task.get(), &Task::succeeded), aborted(task.get(), &Task::aborted);
        QSignalSpy rates(task.get(), &Task::transferRate), childRates(child, &Task::transferRate);
        connect(task.get(), &Task::finished, task.get(), [&] { cleanAtTerminal = entries().isEmpty(); });
        connect(task.get(), &Task::transferRate, task.get(), [&](qint64 speed) {
            activeRate |= speed > 0 && child->getTransferRate() == speed && task->isRunning();
        });
        connect(task.get(), &Task::progress, task.get(), [&](qint64 current, qint64 total) {
            intermediate |= current > 0 && current < total && total == good.size();
        });
        FtbFixture::ResolvedStart::run(*task, *child);
        if (cancel) {
            QTRY_VERIFY_WITH_TIMEOUT(activeRate && intermediate, 4000);
            QVERIFY(task->canAbort());
            QVERIFY(task->abort());
        }
        QVERIFY2(QTest::qWaitFor([&] { return !done.isEmpty(); }, 8000), qPrintable(fault + ": " + paths.join(',')));
        QCoreApplication::processEvents();
        QCOMPARE(childDone.size(), 1);
        QCOMPARE(done.size(), 1);
        QCOMPARE(failed.size(), !success && !cancel ? 1 : 0);
        QCOMPARE(aborted.size(), cancel ? 1 : 0);
        QCOMPARE(succeeded.size(), success ? 1 : 0);
        QCOMPARE(task->getState(), child->getState());
        QVERIFY(cleanAtTerminal && entries().isEmpty());
        QVERIFY(!task->canAbort());
        QVERIFY(wireOk);
        QStringList expected;
        if (second) expected << "/first.jar";
        for (int i = 0; i < (retry ? 1 : initialRequests); ++i) expected << "/fixture.jar";
        QCOMPARE(paths, expected);
        QCOMPARE(task->getTransferRate(), 0);
        QCOMPARE(child->getTransferRate(), 0);
        if (streamed) {
            QVERIFY(activeRate && intermediate);
            QVERIFY(!rates.isEmpty() && !childRates.isEmpty());
            QCOMPARE(rates.last().first().toLongLong(), 0);
            QCOMPARE(childRates.last().first().toLongLong(), 0);
        }
        if (!success) {
            if (!cancel) {
                QVERIFY(!child->failReason().trimmed().isEmpty());
                QCOMPARE(task->failReason(), child->failReason());
                QCOMPARE(firstBeforeCleanup, second ? early : QByteArray());
                QCOMPARE(beforeCleanup, fault == "copy" ? good : QByteArray());
            }
            QVERIFY(!QFileInfo::exists(destination));
            QVERIFY(!instances.getInstanceById(id));
            continue;
        }
        QVERIFY(QFileInfo::exists(destination + "/instance.cfg"));
        QVERIFY(QFileInfo::exists(destination + "/mmc-pack.json"));
        QCOMPARE(read(destination + relative), good);
        if (fault == "copy") QCOMPARE(read(destination + "/.minecraft/mods/matched.jar"), QByteArray("local"));
        QVERIFY(!QFileInfo::exists(destination + firstRelative));
        QVERIFY(!QFileInfo::exists(destination + "/.minecraft/mods/server.jar"));
        QVERIFY(!QFileInfo::exists(destination + "/discard-me"));
        QVERIFY(!QFileInfo::exists(destination + "(1)"));
    }
}
