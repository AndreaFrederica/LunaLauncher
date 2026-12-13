// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::imgurLoopback_data()
{
    QTest::addColumn<QString>("scenario");
    for (const char* name : { "classic", "classic-partial", "single", "bad-json", "false-success", "no-id", "bad-link", "no-link", "http-error",
                              "album", "partial", "no-hash", "album-http", "album-json", "album-no-id", "cancel-image",
                              "cancel-album", "retry-image", "retry-album", "preflight" })
        QTest::newRow(name) << QString::fromLatin1(name);
}

void ClassicWorkflowTest::imgurLoopback()
{
    QFETCH(QString, scenario);
    QTemporaryDir store;
    QVERIFY(store.isValid());
    const QString id = QStringLiteral("N07-loopback");
    QVERIFY(QDir(store.path()).mkdir(id));
    const QDir root(store.filePath(id));
    QFile cfg(root.filePath("instance.cfg"));
    QVERIFY(cfg.open(QIODevice::WriteOnly));
    QVERIFY(cfg.write("[General]\nInstanceType=OneSix\nname=N07 loopback\n") > 0);
    cfg.close();
    QFile pack(root.filePath("mmc-pack.json"));
    QVERIFY(pack.open(QIODevice::WriteOnly));
    QVERIFY(pack.write(R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21.1"}]})") > 0);
    pack.close();

    // As in the Classic instance fixture, any application traffic not explicitly rerouted hits a dead end.
    QTcpServer deny;
    deny.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(deny.listen(QHostAddress::LocalHost));
    QStringList deniedHosts;
    QSignalSpy blocked(&deny, &QTcpServer::newConnection);
    connect(&deny, &QTcpServer::newConnection, &deny, [&] {
        while (auto* socket = deny.nextPendingConnection()) {
            auto reject = [&, socket] {
                if (!socket->canReadLine()) return;
                // Keep only the destination host, never request paths or headers.
                const auto request = socket->readLine().split(' ');
                const auto target = request.value(1);
                const auto url = QUrl::fromEncoded(request.value(0) == "CONNECT" ? "https://" + target : target);
                deniedHosts.append(url.host());
                socket->abort();
            };
            connect(socket, &QTcpSocket::readyRead, socket, reject);
            reject();
        }
    });
    auto appNetwork = APPLICATION->network();
    const auto previousProxy = appNetwork->proxy();
    auto* instances = APPLICATION->instances();
    const auto stores = instances->instanceDirectories();
    auto* settings = APPLICATION->settings();
    const auto retries = settings->get("NetworkRetryLimit");
    const auto concurrency = settings->get("NumberOfConcurrentDownloads");
    const auto manual = settings->get("NumberOfManualRetries");
    const auto restore = qScopeGuard([&] {
        instances->setPrismStores(stores);
        settings->set("NetworkRetryLimit", retries);
        settings->set("NumberOfConcurrentDownloads", concurrency);
        settings->set("NumberOfManualRetries", manual);
        appNetwork->setProxy(previousProxy);
    });
    appNetwork->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", deny.serverPort()));
    QCOMPARE(appNetwork->proxy().type(), QNetworkProxy::HttpProxy);
    QCOMPARE(appNetwork->proxy().hostName(), QStringLiteral("127.0.0.1"));
    QCOMPARE(appNetwork->proxy().port(), deny.serverPort());
    settings->set("NetworkRetryLimit", scenario.startsWith("retry-") ? 1 : 0);
    settings->set("NumberOfConcurrentDownloads", 1);
    settings->set("NumberOfManualRetries", 0);
    instances->setPrismStores({ store.path() });
    auto* instance = instances->getInstanceById(id);
    QVERIFY(instance);
    const QDir folder(QDir(instance->gameRoot()).filePath("screenshots"));
    QVERIFY(folder.mkpath("."));
    const QString title = QStringLiteral("图 A & +#%=");
    const QString first = title + ".v2.png";
    const QString second = QStringLiteral("B two.png");
    QImage png(13, 7, QImage::Format_RGB32);
    png.fill(Qt::red);
    QVERIFY(png.save(folder.filePath(first)));
    png.fill(Qt::blue);
    QVERIFY(png.save(folder.filePath(second)));
    QFile a(folder.filePath(first)), b(folder.filePath(second));
    QVERIFY(a.open(QIODevice::ReadOnly) && b.open(QIODevice::ReadOnly));
    const auto red = a.readAll(), blue = b.readAll();
    a.close();
    b.close();
    const QString hash = QStringLiteral("a+b&c=d% /,雪");
    const QString urlA = QStringLiteral("https://images.invalid/a.png");
    const QString urlB = QStringLiteral("https://images.invalid/b.png");
    const QByteArray form = "title=Minecraft%20Screenshots&privacy=hidden&deletehashes=a%2Bb%26c%3Dd%25%20%2F%2C%E9%9B%AA&deletehashes=b%3F%23";

    struct LocalNetwork final : QNetworkAccessManager {
        QUrl base;
        bool valid = true;
        int posts = 0;
        QNetworkReply* createRequest(Operation op, const QNetworkRequest& input, QIODevice* body) override
        {
            const auto url = input.url();
            const bool allowed = url == base.resolved(QUrl("image")) || url == base.resolved(QUrl("album"));
            valid &= allowed && op == PostOperation && input.rawHeader("Accept") == "application/json"
                     && input.rawHeader("Authorization").trimmed() == ("Client-ID " + BuildConfig.IMGUR_CLIENT_ID.toUtf8()).trimmed();
            QNetworkRequest local(input);
            local.setUrl(allowed ? url : base.resolved(QUrl("blocked")));
            local.setRawHeader("Authorization", "Client-ID synthetic");
            local.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            ++posts;
            return QNetworkAccessManager::createRequest(op, local, body);
        }
    };
    const auto network = makeShared<LocalNetwork>();
    network->setProxy(QNetworkProxy::NoProxy);
    LauncherApi api;
    int images = 0, albums = 0, cancellations = 0;
    bool wireOk = true;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    network->base = QUrl(QStringLiteral("http://127.0.0.1:%1/3/").arg(server.serverPort()));
    // Read the whole POST, not just the request line: multipart PNGs may arrive in several readyRead events.
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, &server, [&, socket, buffer = QByteArray{}]() mutable {
                buffer += socket->readAll();
                const auto end = buffer.indexOf("\r\n\r\n");
                if (end < 0)
                    return;
                const auto headers = buffer.left(end).split('\n');
                const auto header = [&](const QByteArray& name) {
                    for (const auto& line : headers) {
                        if (line.toLower().startsWith(name + ':'))
                            return line.mid(name.size() + 1).trimmed();
                    }
                    return QByteArray{};
                };
                bool lengthOk = false;
                const int length = header("content-length").toInt(&lengthOk);
                if (!lengthOk || length < 0 || length > 1024 * 1024) {
                    wireOk = false;
                    socket->abort();
                    return;
                }
                const auto body = buffer.mid(end + 4);
                if (body.size() < length)
                    return;
                const bool album = headers.first().startsWith("POST /3/album ");
                wireOk &= body.size() == length && header("authorization") == "Client-ID synthetic"
                          && header("accept") == "application/json" && (album || headers.first().startsWith("POST /3/image "));
                int status = 200;
                QByteArray response;
                if (album) {
                    ++albums;
                    wireOk &= header("content-type") == "application/x-www-form-urlencoded" && body == form;
                    response = R"({"success":true,"data":{"id":"group","deletehash":"album-secret"}})";
                    if (scenario == "album-http" || (scenario == "retry-album" && albums == 1))
                        status = 503;
                    if (scenario == "album-json")
                        response = "{";
                    if (scenario == "album-no-id")
                        response = R"({"success":true,"data":{"deletehash":"ignore"}})";
                } else {
                    ++images;
                    const bool isB = body.contains(blue);
                    const auto type = header("content-type");
                    const auto boundary = type.mid(type.indexOf("boundary=") + 9).replace("\"", "");
                    wireOk &= type.startsWith("multipart/form-data;") && type.contains("boundary=") && !boundary.isEmpty()
                              && body.startsWith("--" + boundary + "\r\n") && body.endsWith("--" + boundary + "--\r\n")
                              && body.count("--" + boundary) == 4 && body.contains("name=\"image\"; filename=\"screenshot.png\"")
                              && body.toLower().contains("content-type: image/png") && !body.contains(folder.absolutePath().toUtf8())
                              && body.contains("\r\n\r\n" + (isB ? blue : red) + "\r\n--" + boundary)
                              && body.contains("name=\"type\"\r\n\r\nfile\r\n")
                              && body.contains("name=\"title\"\r\n\r\n" + (isB ? second.chopped(4) : title).toUtf8() + "\r\n");
                    QJsonObject data{ { "id", isB ? "B" : "A" }, { "link", isB ? urlB : urlA }, { "deletehash", isB ? QStringLiteral("b?#") : hash } };
                    if (scenario == "no-id") data.remove("id");
                    if (scenario == "no-link") data.remove("link");
                    if (scenario == "bad-link") data.insert("link", "file:///not-an-image");
                    if (scenario == "no-hash" && isB) data.remove("deletehash");
                    const bool success = scenario != "false-success" && !((scenario == "partial" || scenario == "classic-partial") && isB);
                    response = QJsonDocument(QJsonObject{ { "success", success }, { "data", data } }).toJson(QJsonDocument::Compact);
                    if (scenario == "bad-json") response = "not-json";
                    if (scenario == "http-error" || (scenario == "retry-image" && images == 1)) status = 503;
                }
                const bool cancel = album ? scenario == "cancel-album" : scenario == "cancel-image" && images == 2;
                const QByteArray line = status == 200 ? "200 OK" : "503 Service Unavailable";
                socket->write("HTTP/1.1 " + line + "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(response.size()) + "\r\n\r\n" + (cancel ? response.left(5) : response));
                if (cancel) {
                    // Keep the reply unfinished until the actual API cancellation reaches the active request.
                    QTimer::singleShot(20, &server, [&] { ++cancellations; api.cancelCurrent(); });
                } else {
                    socket->disconnectFromHost();
                }
            });
        }
    });

    // NetJob::updateState sends status before ConcurrentTask queues the child's start().
    // Rewrite both initial and retry URLs; never change the const production BuildConfig.
    bool routed = true;
    int routedCount = 0, aborted = 0;
    const auto route = [&](Net::Request* request) {
        if (!request) {
            routed = false;
            return;
        }
        if (request->url().host() == "127.0.0.1" && request->url().port() == server.serverPort())
            return;
        const auto endpoint = request->url().fileName();
        routed &= request->getState() == Task::State::Inactive && (endpoint == "image" || endpoint == "album")
                  && request->url() == QUrl(BuildConfig.IMGUR_BASE_URL + endpoint);
        request->setUrl(network->base.resolved(QUrl(endpoint)));
        request->setNetwork(network);
        connect(request, &Task::aborted, &server, [&] { ++aborted; });
        ++routedCount;
    };
    struct Interaction final : UserInteraction {
        std::function<void()> onStatus;
        void status(const QString&) override { onStatus(); }
        void deviceCode(const QString&, const QString&, int) override {}
        std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
        std::optional<int> select(const QString&, const QJsonArray&) override { return std::nullopt; }
    } interaction;
    interaction.onStatus = [&] {
        if (auto* job = qobject_cast<NetJob*>(api.currentTask())) {
            job->setAskRetry(false);
            for (auto* child : job->getSubTasks())
                route(qobject_cast<Net::Request*>(child));
        }
    };
    bool timedOut = false;
    QTimer deadline;
    connect(&deadline, &QTimer::timeout, &server, [&] { timedOut = true; api.cancelCurrent(); });
    deadline.start(10000);
    const auto shotA = std::make_shared<ScreenShot>(QFileInfo(a));
    const auto shotB = std::make_shared<ScreenShot>(QFileInfo(b));
    if (scenario.startsWith("classic")) {
        // The Classic page creates the album request before either image has a delete hash.
        auto [one, linkA] = ImgurAPI::makeUpload(shotA);
        auto [two, linkB] = ImgurAPI::makeUpload(shotB);
        auto [album, result] = ImgurAPI::makeAlbum({ shotA, shotB });
        QVERIFY(shotA->m_imgurDeleteHash.isEmpty() && shotB->m_imgurDeleteHash.isEmpty());
        auto uploads = makeShared<NetJob>(QStringLiteral("N07 images"), network, 2);
        auto create = makeShared<NetJob>(QStringLiteral("N07 album"), network, 1);
        uploads->setAskRetry(false);
        create->setAskRetry(false);
        route(one.get());
        route(two.get());
        route(album.get());
        QVERIFY(routed && routedCount == 3);
        uploads->addNetAction(one);
        uploads->addNetAction(two);
        create->addNetAction(album);
        SequentialTask chain;
        chain.addTask(uploads);
        chain.addTask(create);
        QSignalSpy finished(&chain, &Task::finished);
        chain.start();
        QTRY_VERIFY_WITH_TIMEOUT(chain.isFinished(), 9000);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(images, 2);
        QCOMPARE(*linkA, urlA);
        QCOMPARE(shotA->m_imgurDeleteHash, hash);
        if (scenario == "classic-partial") {
            QCOMPARE(chain.getState(), Task::State::Failed);
            QCOMPARE(two->getState(), Task::State::Failed);
            QCOMPARE(album->getState(), Task::State::Inactive);
            QCOMPARE(albums, 0);
            QVERIFY(linkB->isEmpty() && shotB->m_url.isEmpty() && shotB->m_imgurId.isEmpty() && shotB->m_imgurDeleteHash.isEmpty());
            QVERIFY(result->id.isEmpty() && result->deleteHash.isEmpty());
        } else {
            QVERIFY2(chain.wasSuccessful(), qPrintable(chain.failReason()));
            QCOMPARE(albums, 1);
            QCOMPARE(*linkB, urlB);
            QCOMPARE(shotB->m_imgurDeleteHash, QStringLiteral("b?#"));
            QCOMPARE(result->id, QStringLiteral("group"));
            QCOMPARE(result->deleteHash, QStringLiteral("album-secret"));
        }
    } else if (scenario == "preflight") {
        auto [missing, link] = ImgurAPI::makeUpload(std::make_shared<ScreenShot>(QFileInfo(root.filePath("missing.png"))));
        auto empty = ImgurAPI::makeAlbum({});
        auto nullShot = ImgurAPI::makeAlbum({ ScreenShot::Ptr{} });
        auto noHash = ImgurAPI::makeAlbum({ shotA });
        for (const auto& request : { missing, empty.first, nullShot.first, noHash.first }) {
            route(request.get());
            QVERIFY(routed);
            QSignalSpy finished(request.get(), &Task::finished);
            request->start();
            QTRY_VERIFY(request->isFinished());
            QCOMPARE(finished.count(), 1);
            QCOMPARE(request->getState(), Task::State::Failed);
            QVERIFY(!request->failReason().isEmpty());
        }
        QVERIFY(link->isEmpty() && empty.second->id.isEmpty() && nullShot.second->id.isEmpty() && noHash.second->id.isEmpty());
        const auto outside = api.execute("instance.screenshot.upload", { { "instance", id }, { "file", cfg.fileName() } }, interaction);
        QVERIFY(!outside.value("ok").toBool());
        QCOMPARE(outside.value("exitCode").toInt(), 2);
        QCOMPARE(network->posts, 0);
    } else if (scenario == "album" || scenario.startsWith("album-") || scenario.startsWith("cancel-") || scenario == "partial"
               || scenario == "no-hash" || scenario == "retry-album") {
        const auto reply = api.execute("instance.screenshot.upload-album",
                                       { { "instance", id }, { "files", QJsonArray{ first, second } } }, interaction);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(reply.value("error").toString()));
        const auto data = reply.value("data").toObject();
        const auto results = data.value("images").toArray();
        const bool partial = scenario == "partial" || scenario == "cancel-image";
        const bool complete = scenario == "album" || scenario == "retry-album";
        QCOMPARE(images, 2);
        QCOMPARE(albums, partial || scenario == "no-hash" ? 0 : (scenario == "retry-album" ? 2 : 1));
        QCOMPARE(routedCount, partial ? 2 : 3);
        QCOMPARE(results.size(), partial ? 1 : 2);
        QCOMPARE(results.at(0).toObject(), (QJsonObject{ { "id", "A" }, { "url", urlA } }));
        if (!partial)
            QCOMPARE(results.at(1).toObject(), (QJsonObject{ { "id", "B" }, { "url", urlB } }));
        QVERIFY(data.value("complete").isBool());
        QCOMPARE(data.value("complete").toBool(), complete);
        QCOMPARE(data.value("error").toString().isEmpty(), complete);
        if (complete) {
            QCOMPARE(data.value("id").toString(), QStringLiteral("group"));
            QCOMPARE(data.value("url").toString(), QStringLiteral("https://imgur.com/a/group"));
            QCOMPARE(data.value("deleteHash").toString(), QStringLiteral("album-secret"));
        } else {
            QVERIFY(!data.contains("id") && !data.contains("url") && !data.contains("deleteHash"));
        }
        QCOMPARE(api.isCancellationRequested(), scenario.startsWith("cancel-"));
        QCOMPARE(cancellations, scenario.startsWith("cancel-") ? 1 : 0);
        QCOMPARE(aborted, cancellations);
    } else {
        const auto reply = api.execute("instance.screenshot.upload", { { "instance", id }, { "file", first } }, interaction);
        const bool success = scenario == "single" || scenario == "retry-image";
        QCOMPARE(reply.value("ok").toBool(), success);
        QCOMPARE(images, scenario == "retry-image" ? 2 : 1);
        QCOMPARE(albums, 0);
        QCOMPARE(routedCount, 1);
        if (success) {
            const auto data = reply.value("data").toObject();
            QCOMPARE(data.value("url").toString(), urlA);
            QCOMPARE(data.value("id").toString(), QStringLiteral("A"));
            QCOMPARE(data.value("path").toString(), folder.absoluteFilePath(first));
            QVERIFY(!data.contains("deleteHash"));
        } else {
            QVERIFY(!reply.value("error").toString().isEmpty());
            QVERIFY(!reply.contains("data"));
        }
    }
    QVERIFY(!timedOut);
    QVERIFY(!api.currentTask());
    QVERIFY(routed && network->valid);
    QVERIFY2(wireOk, "Unexpected POST method, headers, multipart bytes or percent-encoded album body");
    QCOMPARE(network->posts, images + albums);
    QVERIFY2(blocked.isEmpty(), qPrintable(deniedHosts.join(", ")));
}
