// SPDX-License-Identifier: GPL-3.0-only
#include <QDir>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <vector>
#include "Application.h"
#include "ResourceDownloadTask.h"
#include "Version.h"
#include "minecraft/mod/MetadataHandler.h"
#include "minecraft/mod/Resource.h"
#include "minecraft/mod/ResourceFolderModel.h"
#include "modplatform/ModApiMirror.h"
#include "modplatform/modrinth/ModrinthCheckUpdate.h"
#include "settings/SettingsObject.h"

void ClassicWorkflowTest::mirrorChannelUpdates_data()
{
    QTest::addColumn<QStringList>("channels");
    QTest::addColumn<QStringList>("responses");  // one per expected POST; empty string means absent hash
    QTest::addColumn<QString>("accepted");       // canonical channel; empty means exhausted
    QTest::addColumn<bool>("batch");
    QTest::addColumn<bool>("loaderless");
    QTest::addColumn<bool>("sameHash");
    const auto add = [](const char* name, QStringList channels, QStringList responses, QString accepted,
                        bool batch = false, bool loaderless = false, bool sameHash = false) {
        QTest::newRow(name) << channels << responses << accepted << batch << loaderless << sameHash;
    };
    add("beta-then-release", { "release" }, { "beta", "ReLeAsE" }, "release");
    add("unknown-then-beta", { "release", "beta" }, { "preview", "beta" }, "beta");
    add("missing-then-release", { "release" }, { "", "release" }, "release");
    add("batch-retry-only-rejected", { "release" }, { "alpha", "release" }, "release", true);
    add("batch-partial-failure", { "release" }, { "beta", "alpha" }, "", true);
    add("all-rejected", { "release" }, { "alpha", "beta" }, "");
    add("empty-mirror", { "release" }, { "", "" }, "");
    add("loaderless-rejected", { "release" }, { "beta" }, "", false, true);
    add("empty-filter-accepts-alpha", {}, { "alpha" }, "alpha");
    add("first-hit-stops", { "release" }, { "release" }, "release");
    add("already-current", { "release" }, { "beta", "release" }, "release", false, false, true);
}

void ClassicWorkflowTest::mirrorChannelUpdates()
{
    QFETCH(QStringList, channels);
    QFETCH(QStringList, responses);
    QFETCH(QString, accepted);
    QFETCH(bool, batch);
    QFETCH(bool, loaderless);
    QFETCH(bool, sameHash);

    QTemporaryDir root;
    QVERIFY(root.isValid());
    ResourceFolderModel model(QDir(root.path()), nullptr, true, true);
    const QString hashA(128, 'a'), hashB(128, 'b');
    Resource a, b;
    const auto init = [&](Resource& resource, const QString& project, const QString& hash) {
        Metadata::ModStruct meta;
        meta.provider = ModPlatform::ResourceProvider::MODRINTH;
        meta.name = meta.slug = project;
        meta.filename = project + ".jar";
        meta.project_id = project;
        meta.file_id = project + "Old";
        meta.version_number = "old";
        meta.hash_format = "sha512";
        meta.hash = hash;
        if (!loaderless) meta.loaders = ModPlatform::Fabric;
        resource.setMetadata(meta);
        resource.setStatus(ResourceStatus::INSTALLED);
    };
    init(a, "projectA", hashA);
    init(b, "projectB", hashB);
    QList<Resource*> resources{ &a };
    if (batch) resources.append(&b);
    std::vector<Version> versions{ Version("1.21.1") };
    QList<ModPlatform::ModLoaderType> loaders;
    if (!loaderless) loaders = { ModPlatform::Fabric, ModPlatform::Forge };

    QList<QJsonObject> posts;
    bool wireOk = true;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString base = QStringLiteral("http://127.0.0.1:%1/v2").arg(server.serverPort());
    const auto version = [&](const QString& project, const QString& id, const QString& channel, const QString& hash, int round) {
        const QJsonObject file{ { "filename", id + ".jar" }, { "primary", true }, { "url", base + "/" + id + ".jar" },
                                { "hashes", QJsonObject{ { "sha512", hash } } } };
        QJsonArray tags;
        if (!loaderless) tags.append(round == 0 ? "fabric" : "forge");
        return QJsonObject{ { "project_id", project }, { "id", id }, { "name", id }, { "version_number", id },
                            { "version_type", channel }, { "date_published", "2026-01-01T00:00:00Z" },
                            { "game_versions", QJsonArray{ "1.21.1" } }, { "loaders", tags }, { "files", QJsonArray{ file } } };
    };
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, bytes = QByteArray{}]() mutable {
                bytes += socket->readAll();
                const auto end = bytes.indexOf("\r\n\r\n");
                if (end < 0) return;
                const auto lines = bytes.left(end).split('\n');
                bool ok = false;
                int length = -1;
                for (const auto& line : lines) {
                    if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toInt(&ok);
                }
                if (!ok || length < 0 || length > 65536) {
                    wireOk = false;
                    socket->abort();
                    return;
                }
                if (bytes.size() < end + 4 + length) return;
                const auto body = QJsonDocument::fromJson(bytes.mid(end + 4, length));
                wireOk &= lines.first().startsWith("POST /v2/version_files/update HTTP/") && body.isObject();
                const int round = int(posts.size());
                posts.append(body.object());
                // Ignore version_types deliberately. The update endpoint returns one version per hash, not a list.
                QJsonObject reply;
                const auto channel = responses.value(round);
                if (!channel.isEmpty()) {
                    const auto id = sameHash && round == 1 ? QStringLiteral("projectAOld") : QStringLiteral("A%1").arg(round);
                    const auto hash = sameHash && round == 1 ? hashA : QString(128, round == 0 ? 'c' : 'd');
                    reply.insert(hashA, version("projectA", id, channel, hash, round));
                }
                if (batch && round == 0)
                    reply.insert(hashB, version("projectB", "B0", "release", QString(128, 'e'), round));
                const auto payload = QJsonDocument(reply).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(payload.size()) + "\r\n\r\n" + payload);
                socket->disconnectFromHost();
            });
        }
    });

    auto* settings = APPLICATION->settings();
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto mirror = settings->get("ModrinthMirror");
    const auto url = settings->get("ModrinthMirrorURL");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto restore = qScopeGuard([&] {
        settings->set("ModrinthMirror", mirror);
        settings->set("ModrinthMirrorURL", url);
        settings->set("NetworkRetryLimit", retries);
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    settings->set("NetworkRetryLimit", 0);
    settings->set("ModrinthMirror", int(ModApiMirror::Custom));
    settings->set("ModrinthMirrorURL", base);
    QCOMPARE(ModApiMirror::modrinthBaseUrl(), base);

    ModrinthCheckUpdate check(resources, versions, loaders, &model, channels);
    QSignalSpy finished(&check, &Task::finished);
    QSignalSpy failures(&check, &CheckUpdateTask::checkFailed);
    check.start();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
    QVERIFY2(check.wasSuccessful(), qPrintable(check.failReason()));
    QVERIFY(wireOk);
    QCOMPARE(posts.size(), responses.size());
    for (int i = 0; i < posts.size(); ++i) {
        const auto& post = posts.at(i);
        QCOMPARE(post.value("algorithm").toString(), QStringLiteral("sha512"));
        QCOMPARE(post.value("game_versions").toArray(), QJsonArray{ "1.21.1" });
        QCOMPARE(post.contains("version_types"), !channels.isEmpty());
        if (!channels.isEmpty()) QCOMPARE(post.value("version_types").toArray(), QJsonArray::fromStringList(channels));
        QCOMPARE(post.contains("loaders"), !loaderless);
        if (!loaderless) QCOMPARE(post.value("loaders").toArray(), QJsonArray{ i == 0 ? "fabric" : "forge" });
        const auto hashes = post.value("hashes").toArray();
        QCOMPARE(hashes.size(), batch && i == 0 ? 2 : 1);
        QVERIFY(hashes.contains(hashA));
        QCOMPARE(hashes.contains(hashB), batch && i == 0);
    }

    const bool found = !accepted.isEmpty();
    QCOMPARE(failures.size(), int(!found));
    if (!found) {
        QCOMPARE(failures.first().at(0).value<Resource*>(), &a);
        QVERIFY(!failures.first().at(1).toString().isEmpty());
        QVERIFY(failures.first().at(2).toUrl().isEmpty());
    }
    const QString expectedId = sameHash ? QStringLiteral("projectAOld") : QStringLiteral("A%1").arg(responses.size() - 1);
    const auto updates = check.getUpdates();
    const auto deps = check.getDependencies();
    QCOMPARE(int(updates.size()), int(found && !sameHash) + int(batch));
    QCOMPARE(deps.size(), int(found) + int(batch));
    QStringList updateIds, dependencyIds;
    for (const auto& update : updates) {
        QVERIFY(update.download);
        QVERIFY(update.new_version_type.has_value());
        const auto id = update.download->getVersionID().toString();
        updateIds.append(id);
        QCOMPARE(update.old_hash, id == "B0" ? hashB : hashA);
        QCOMPARE(update.new_version, id);
        QCOMPARE(update.new_version_type->toString(), id == "B0" ? QStringLiteral("release") : accepted);
    }
    for (const auto& dep : deps) {
        QVERIFY(dep && dep->pack);
        const auto id = dep->version.fileId.toString();
        dependencyIds.append(id);
        QCOMPARE(dep->pack->addonId.toString(), id == "B0" ? QStringLiteral("projectB") : QStringLiteral("projectA"));
        QCOMPARE(dep->version.version_type.toString(), id == "B0" ? QStringLiteral("release") : accepted);
    }
    QCOMPARE(updateIds.count(expectedId), int(found && !sameHash));
    QCOMPARE(dependencyIds.count(expectedId), int(found));
    QCOMPARE(updateIds.count("B0"), int(batch));
    QCOMPARE(dependencyIds.count("B0"), int(batch));
}
