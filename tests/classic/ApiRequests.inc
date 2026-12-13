// SPDX-License-Identifier: GPL-3.0-only
#include "net/ApiHeaderProxy.h"
#include "net/RPCSink.h"

void ClassicWorkflowTest::apiHeaderRouting()
{
    auto* settings = APPLICATION->settings();
    const auto token = settings->get("ModrinthToken");
    auto restore = qScopeGuard([&] { settings->set("ModrinthToken", token); });
    settings->set("ModrinthToken", "test-token");
    const Net::ModrinthDownloadMeta metadata{ "dependency", "1.20.1", "fabric", "parent" };
    Net::ApiHeaderProxy proxy(metadata);
    for (const auto& url : { BuildConfig.MODRINTH_PROD_URL, BuildConfig.MODRINTH_STAGING_URL, BuildConfig.FLAME_BASE_URL,
                             "https://" + BuildConfig.FLAME_DOWNLOAD_HOST, "https://" + BuildConfig.MODRINTH_DOWNLOAD_HOST,
                             "https://" + BuildConfig.MODRINTH_DOWNLOAD_HOST + ".invalid", QStringLiteral("https://unrelated.invalid") }) {
        QNetworkRequest request{ QUrl(url) };
        proxy.writeHeaders(request);
        const auto host = request.url().host();
        const bool flame = host == QUrl(BuildConfig.FLAME_BASE_URL).host() || host == BuildConfig.FLAME_DOWNLOAD_HOST;
        const bool modrinth = host == QUrl(BuildConfig.MODRINTH_PROD_URL).host() || host == QUrl(BuildConfig.MODRINTH_STAGING_URL).host();
        QCOMPARE(request.hasRawHeader("x-api-key"), flame && bool(APPLICATION->capabilities() & Application::SupportsFlame));
        QCOMPARE(request.rawHeader("Authorization"), modrinth ? QByteArray("test-token") : QByteArray());
        QCOMPARE(request.rawHeader("modrinth-download-meta"), host == BuildConfig.MODRINTH_DOWNLOAD_HOST ? metadata.toJson() : QByteArray());
    }
}

void ClassicWorkflowTest::rpcPostRetry()
{
    auto* settings = APPLICATION->settings();
    const auto limit = settings->get("NetworkRetryLimit");
    auto restore = qScopeGuard([&] { settings->set("NetworkRetryLimit", limit); });
    settings->set("NetworkRetryLimit", 1);
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QByteArray body("first=two&raw=%2B%25");
    int attempts = 0;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, bytes = QByteArray{}]() mutable {
                bytes += socket->readAll();
                const auto end = bytes.indexOf("\r\n\r\n");
                if (end < 0 || bytes.size() < end + 4 + body.size()) return;
                QVERIFY(bytes.startsWith("POST /rpc HTTP/"));
                QCOMPARE(bytes.mid(end + 4), body);
                socket->write(++attempts == 1 ? "HTTP/1.1 503 Busy\r\nContent-Length: 3\r\nConnection: close\r\n\r\nbad"
                                              : "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\ngood");
                socket->disconnectFromHost();
            });
        }
    });
    const QUrl url(QStringLiteral("http://127.0.0.1:%1/rpc").arg(server.serverPort()));
    auto [request, result] = Net::RPC::make<QByteArray>({ { Net::HttpMethod::Post, url, body },
                                                          [](const QByteArray& data) -> Result<QByteArray> { return data; } });
    QVERIFY(request && result);
    auto network = makeShared<QNetworkAccessManager>();
    network->setProxy(QNetworkProxy::NoProxy);
    {
        NetJob job("RPC retry", network, 1);
        QVERIFY(job.addNetAction(request));
        job.start();
        QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 6000);
        QVERIFY2(job.wasSuccessful(), qPrintable(job.failReason()));
    }
    QCOMPARE(attempts, 2);
    QCOMPARE(*result, QByteArray("good"));
}
