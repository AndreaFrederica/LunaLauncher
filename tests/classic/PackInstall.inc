// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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
#include <QUuid>
#include <QUrl>
#include <memory>
#include "Application.h"
#include "InstanceList.h"
#include "InstanceTask.h"
#include "modplatform/atlauncher/ATLPackInstallTask.h"
#include "modplatform/technic/SingleZipPackInstallTask.h"
#include "modplatform/technic/SolderPackInstallTask.h"
#include "settings/SettingsObject.h"

#ifndef Q_MOC_RUN
namespace P02Fixture {
// As in classic/FTB.inc: inject only the resolved catalog, not a fake downloader.
// The normal ATL entry point fetches a compile-time HTTPS URL and Minecraft metadata.
using Atl = ATLauncher::PackInstallTask;
template <class Tag, typename Tag::Type Member>
struct Access {
    friend typename Tag::Type get(Tag) { return Member; }
};
struct Manifest {
    using Type = ATLauncher::PackVersion Atl::*;
    friend Type get(Manifest);
};
struct AtlDownloadMethod {
    using Type = void (Atl::*)();
    friend Type get(AtlDownloadMethod);
};
template struct Access<Manifest, &Atl::m_version>;
template struct Access<AtlDownloadMethod, &Atl::downloadMods>;

struct LocalAtl final : Atl {
    LocalAtl(const QString& url, const QString& file, const QString& md5, const QString& fault)
        : Atl(nullptr, "P02", "1")
    {
        if (fault == "syntax" || fault == "schema") {
            response = fault == "syntax" ? "{" : "{}";
            return;
        }
        ATLauncher::VersionMod mod{};
        mod.client = true;
        mod.name = "fixture";
        mod.url = url;
        mod.file = fault == "path" ? "../invalid.zip" : file;
        mod.download = ATLauncher::DownloadType::Direct;
        mod.type = ATLauncher::ModType::Extract;
        mod.extractTo = ATLauncher::ModType::Mods;
        mod.md5 = md5;
        auto& pack = this->*get(Manifest{});
        pack.minecraft = "1.21.1";
        pack.noConfigs = true;
        pack.mods.append(mod);
    }
    void executeTask() override
    {
        if (response.isEmpty()) {
            (this->*get(AtlDownloadMethod{}))();
            return;
        }
        dispatched = QMetaObject::invokeMethod(this, "onDownloadSucceeded", Qt::DirectConnection, Q_ARG(QByteArray*, &response));
    }
    QByteArray response;
    bool dispatched = false;
};

inline QByteArray archive()
{
    // Stored config/p02.txt = local-only. Add a legal ZIP comment to pace real Qt progress samples.
    auto zip = QByteArray::fromBase64("UEsDBBQAAAAAAHcFjl0s6tRfCgAAAAoAAAAOAAAAY29uZmlnL3AwMi50eHRsb2NhbC1vbmx5UEsBAhQAFAAAAAAAdwWOXSzq1F8KAAAACgAAAA4AAAAAAAAAAAAAAIABAAAAAGNvbmZpZy9wMDIudHh0UEsFBgAAAAABAAEAPAAAADYAAAAAAA==");
    zip[zip.size() - 1] = char(0x80); // little-endian 32768
    return zip + QByteArray(32768, 'z');
}
inline QString md5(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Md5).toHex());
}
} // namespace P02Fixture
#endif

void ClassicWorkflowTest::packInstallLoopback_data()
{
    QTest::addColumn<QString>("provider");
    QTest::addColumn<QString>("failure");
    const auto add = [](const QString& provider, const QString& failure) {
        QTest::newRow(qPrintable(provider + "-" + failure)) << provider << failure;
    };
    for (const QString provider : { QStringLiteral("atl"), QStringLiteral("single"), QStringLiteral("solder") }) {
        add(provider, "http");
        add(provider, "archive");
        add(provider, "cancel");
        if (provider != "single") {
            add(provider, "checksum");
            add(provider, "schema");
            add(provider, "syntax");
        }
    }
    add("atl", "path");
    add("solder", "second");
    add("solder", "manifest-http");
}

void ClassicWorkflowTest::packInstallLoopback()
{
    QFETCH(QString, provider);
    QFETCH(QString, failure);
    const bool atl = provider == "atl", solder = provider == "solder";
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto* settings = APPLICATION->settings();
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto backend = settings->get("DownloadBackend");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto prompts = settings->get("NumberOfManualRetries");
    const auto concurrency = settings->get("NumberOfConcurrentDownloads");
    const auto restore = qScopeGuard([&] {
        settings->set("NumberOfConcurrentDownloads", concurrency);
        settings->set("NumberOfManualRetries", prompts);
        settings->set("NetworkRetryLimit", retries);
        settings->set("DownloadBackend", backend);
        network->setProxy(proxy);
    });
    settings->set("DownloadBackend", 0);
    settings->set("NetworkRetryLimit", 0);
    settings->set("NumberOfManualRetries", 0);
    settings->set("NumberOfConcurrentDownloads", 1);
    QCOMPARE(settings->get("DownloadBackend").toInt(), 0);
    InstanceList instances(settings, root.path());
    const QString id = "P02Pack";
    const QString destination = root.filePath(id);
    const QDir staging(root.filePath(".tmp"));
    const auto entries = [&] { return staging.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot); };
    const QString file = "p02-" + QUuid::createUuid().toString(QUuid::Id128) + ".zip";
    const auto good = P02Fixture::archive();
    const auto first = QByteArray::fromBase64("UEsDBBQAAAAAAKMFjl1X7nGSBQAAAAUAAAAQAAAAY29uZmlnL2Vhcmx5LnR4dGZpcnN0UEsBAhQAFAAAAAAAowWOXVfucZIFAAAABQAAABAAAAAAAAAAAAAAAIABAAAAAGNvbmZpZy9lYXJseS50eHRQSwUGAAAAAAEAAQA+AAAAMwAAAAAA");
    const QString manifestPath = "/modpack/p02/1";
    const QString payloadPath = "/" + file;
    QString fault, checksum;
    QByteArray payload;
    QStringList paths;
    bool wireOk = true;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    // Also deny anything unexpected: this endpoint never tunnels CONNECT or forwards requests.
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", server.serverPort()));
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, &server, [&, socket, request = QByteArray{}]() mutable {
                request += socket->readAll();
                if (!request.contains("\r\n\r\n"))
                    return;
                const auto line = request.left(request.indexOf('\r')).split(' ');
                const auto url = QUrl::fromEncoded(line.value(1));
                const auto path = url.path();
                paths.append(path);
                const bool allowed = line.value(0) == "GET" && (url.isRelative() || url == QUrl(base + path)) &&
                                     (path == payloadPath || (solder && (path == manifestPath || path == "/first.zip")));
                wireOk &= allowed;
                if (!allowed || (path == manifestPath && fault == "manifest-http") || (path == payloadPath && fault == "http")) {
                    socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                QByteArray bytes = payload;
                if (path == manifestPath) {
                    QJsonArray mods;
                    if (fault == "second")
                        mods.append(QJsonObject{ { "name", "early" }, { "md5", P02Fixture::md5(first) }, { "url", base + "/first.zip" } });
                    mods.append(QJsonObject{ { "name", "fixture" }, { "md5", checksum }, { "url", base + payloadPath } });
                    bytes = QJsonDocument(QJsonObject{ { "minecraft", "1.21.1" }, { "mods", mods } }).toJson(QJsonDocument::Compact);
                    if (fault == "syntax") bytes = "{";
                    if (fault == "schema") bytes = "{}";
                } else if (path == "/first.zip") {
                    bytes = first;
                }
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(bytes.size()) + "\r\n\r\n");
                if (path != payloadPath) {
                    socket->write(bytes);
                    socket->disconnectFromHost();
                    return;
                }
                // Split over several progress intervals. For cancellation leave the last bytes outstanding.
                socket->write(bytes.left(8192));
                QTimer::singleShot(180, socket, [socket, bytes] { socket->write(bytes.mid(8192, 8192)); });
                QTimer::singleShot(360, socket, [socket, bytes] { socket->write(bytes.mid(16384, 8192)); });
                if (fault != "cancel") {
                    QTimer::singleShot(540, socket, [socket, bytes] {
                        socket->write(bytes.mid(24576));
                        socket->disconnectFromHost();
                    });
                }
            });
        }
    });

    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool retry = attempt == 1;
        fault = retry ? QString() : failure;
        paths.clear();
        const bool broken = fault == "archive" || fault == "second";
        const bool parse = fault == "syntax" || fault == "schema";
        const bool fetch = !parse && fault != "path" && fault != "manifest-http";
        payload = broken ? QByteArray(good.size(), '!') : good;
        checksum = fault == "checksum" ? QString(32, '0') : P02Fixture::md5(payload);
        QVERIFY(entries().isEmpty());
        QVERIFY(!QFileInfo::exists(destination));
        InstanceTask* child = nullptr;
        if (atl)
            child = new P02Fixture::LocalAtl(base + payloadPath, file, checksum, fault);
        else if (solder)
            child = new Technic::SolderPackInstallTask(network.get(), QUrl(base), "p02", "1", "1.21.1");
        else
            child = new Technic::SingleZipPackInstallTask(QUrl(base + payloadPath), "1.21.1");
        child->setName(id);
        child->setIcon("default");
        child->setCopyTemplateDir(false);
        child->setDownloadGameFiles(false);
        bool partial = false, cleanAtFinish = false, sampled = false, advanced = false;
        QString stage;
        // Observe the partially extracted first Solder archive before InstanceStaging removes it.
        connect(child, &Task::failed, child, [&] {
            partial = QFileInfo::exists(stage + "/minecraft/config/early.txt");
        });
        std::unique_ptr<Task> task(instances.wrapInstanceTask(child, root.path()));
        QCOMPARE(entries().size(), 1);
        stage = staging.filePath(entries().first());
        if (!retry) {
            QFile marker(stage + "/failed-attempt");
            QVERIFY(marker.open(QIODevice::WriteOnly));
            QCOMPARE(marker.write("old"), 3);
        }
        QSignalSpy finished(task.get(), &Task::finished), childFinished(child, &Task::finished);
        QSignalSpy failed(task.get(), &Task::failed), succeeded(task.get(), &Task::succeeded), aborted(task.get(), &Task::aborted);
        QSignalSpy rates(task.get(), &Task::transferRate), progress(task.get(), &Task::progress), status(task.get(), &Task::status);
        connect(task.get(), &Task::finished, task.get(), [&] { cleanAtFinish = entries().isEmpty(); });
        connect(task.get(), &Task::stepProgress, task.get(), [&](const TaskStepProgress& step) {
            if (step.label != file || step.progressUnit != "bytes" || step.state != TaskStepState::Running)
                return;
            sampled |= step.transferRate > 0;
            advanced |= step.current > 0 && step.current < step.total && step.total == payload.size();
        });
        task->start();
        if (atl && parse)
            QVERIFY(static_cast<P02Fixture::LocalAtl*>(child)->dispatched);
        if (fault == "cancel") {
            QTRY_VERIFY_WITH_TIMEOUT(advanced && sampled && !progress.isEmpty(), 4000);
            QVERIFY(task->canAbort());
            QVERIFY(task->abort());
        }
        QVERIFY2(QTest::qWaitFor([&] { return !finished.isEmpty(); }, 6000),
                 qPrintable(provider + "/" + fault + ": missing terminal event; stage=" + stage + ", requests=" + paths.join(',')));
        QCoreApplication::processEvents();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(childFinished.size(), 1);
        QCOMPARE(succeeded.size(), retry ? 1 : 0);
        QCOMPARE(aborted.size(), fault == "cancel" ? 1 : 0);
        QCOMPARE(failed.size(), !retry && fault != "cancel" ? 1 : 0);
        QCOMPARE(task->getState(), child->getState());
        QCOMPARE(task->wasSuccessful(), retry);
        QVERIFY(cleanAtFinish && entries().isEmpty());
        QVERIFY(!task->canAbort());
        QVERIFY(!task->abort());
        QVERIFY(wireOk);
        QStringList expected;
        if (solder) expected << manifestPath;
        if (fault == "second") expected << "/first.zip";
        if (fetch) expected << payloadPath;
        QCOMPARE(paths, expected);
        QCOMPARE(task->getTransferRate(), 0);
        if (fetch && fault != "http") {
            QVERIFY(!status.isEmpty() && !progress.isEmpty());
            QVERIFY(advanced && sampled);
            bool positive = false;
            for (qsizetype i = 0; i < rates.size(); ++i)
                positive |= rates.at(i).first().toLongLong() > 0;
            QVERIFY(positive);
            QCOMPARE(rates.last().first().toLongLong(), 0);
            int seen = 0;
            for (const auto& step : task->getStepProgress()) {
                if (step->label != file) continue;
                ++seen;
                QCOMPARE(step->progressUnit, QStringLiteral("bytes"));
                QCOMPARE(step->transferRate, 0);
                QCOMPARE(step->state, fault == "checksum" || fault == "cancel" ? TaskStepState::Failed : TaskStepState::Succeeded);
            }
            QCOMPARE(seen, 1);
        }
        if (!retry) {
            if (fault != "cancel") {
                QVERIFY(!task->failReason().trimmed().isEmpty());
                QCOMPARE(failed.first().first().toString(), child->failReason());
                QCOMPARE(task->failReason(), child->failReason());
            }
            QCOMPARE(partial, fault == "second");
            QVERIFY(!QFileInfo::exists(destination));
            QVERIFY(!instances.getInstanceById(id));
        } else {
            QVERIFY(QFileInfo::exists(destination + "/instance.cfg"));
            QVERIFY(QFileInfo::exists(destination + "/mmc-pack.json"));
            QVERIFY(!QFileInfo::exists(destination + "/failed-attempt"));
            QVERIFY(!QFileInfo::exists(destination + "/minecraft/config/early.txt"));
            QVERIFY(!QFileInfo::exists(destination + "(1)"));
            QFile result(destination + (atl ? "/minecraft/mods/config/p02.txt" : "/minecraft/config/p02.txt"));
            QVERIFY2(result.open(QIODevice::ReadOnly), qPrintable(result.fileName()));
            QCOMPARE(result.readAll(), QByteArray("local-only"));
        }
    }
}
