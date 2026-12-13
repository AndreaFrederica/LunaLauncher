// SPDX-License-Identifier: GPL-3.0-only
namespace {
static QByteArray skinFixturePng(QColor color, int height = 64)
{
    QImage image(64, height, QImage::Format_ARGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
        return {};
    return bytes;
}

// HTTP only, one bounded request per connection. No forwarding, DNS, TLS or external redirects.
struct SkinLoopback {
    struct Message {
        QByteArray method;
        QString path;
        QMap<QByteArray, QByteArray> headers;
        QByteArray body;
    };
    QList<Message> received;
    QMap<QString, QByteArray> images;
    int status = 204;
    bool hold = false;
    bool valid = true;
    QTcpServer server;

    QUrl url(const QString& path) const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()) + path); }

    bool listen()
    {
        server.setProxy(QNetworkProxy::NoProxy);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto* socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, &server, [this, socket, bytes = QByteArray{}]() mutable {
                    bytes += socket->readAll();
                    const auto end = bytes.indexOf("\r\n\r\n");
                    if (bytes.size() > 1024 * 1024) {
                        valid = false;
                        socket->abort();
                        return;
                    }
                    if (end < 0)
                        return;
                    auto lines = bytes.left(end).split('\n');
                    const auto request = lines.takeFirst().trimmed().split(' ');
                    const auto target = QUrl::fromEncoded(request.value(1));
                    const auto path = target.path();
                    if (request.size() != 3 || request.first() == "CONNECT" || !path.startsWith('/') ||
                        (!target.isRelative() && target != url(path))) {
                        valid = false;
                        socket->abort();
                        return;
                    }
                    Message message{ request.first(), path, {}, {} };
                    for (const auto& line : lines) {
                        const auto colon = line.indexOf(':');
                        if (colon > 0)
                            message.headers.insert(line.left(colon).toLower(), line.mid(colon + 1).trimmed());
                    }
                    bool ok = false;
                    const auto length = message.headers.value("content-length", "0").toInt(&ok);
                    if (!ok || length < 0 || length > 1024 * 1024 || message.headers.contains("transfer-encoding")) {
                        valid = false;
                        socket->abort();
                        return;
                    }
                    if (bytes.size() < end + 4 + length)
                        return;
                    message.body = bytes.mid(end + 4);
                    valid &= message.body.size() == length;
                    received.append(message);
                    if (hold) {
                        QTimer::singleShot(4000, socket, &QTcpSocket::abort);
                        return;
                    }
                    const auto body = images.value(path);
                    const int code = images.contains(path) ? 200 : status;
                    socket->write("HTTP/1.1 " + QByteArray::number(code) + " Fixture\r\nConnection: close\r\nContent-Length: " +
                                  QByteArray::number(body.size()) + "\r\nContent-Type: image/png\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
        return server.listen(QHostAddress::LocalHost);
    }
};

}  // namespace

void ClassicWorkflowTest::skinProfileRequests_data()
{
    QTest::addColumn<QByteArray>("method");
    QTest::addColumn<QString>("endpoint");
    QTest::addColumn<QString>("value");
    QTest::addColumn<int>("status");
    const QString upload = "/minecraft/profile/skins";
    const QString cape = "/minecraft/profile/capes/active";
    QTest::newRow("classic") << QByteArray("POST") << upload << QStringLiteral("CLASSIC") << 200;
    QTest::newRow("slim-api") << QByteArray("POST") << upload << QStringLiteral("slim") << 204;
    QTest::newRow("delete") << QByteArray("DELETE") << (upload + "/active") << QString() << 204;
    QTest::newRow("equip") << QByteArray("PUT") << cape << QStringLiteral("cape-雪-\"a\\b") << 204;
    QTest::newRow("unequip") << QByteArray("DELETE") << cape << QString() << 204;
    QTest::newRow("forbidden") << QByteArray("POST") << upload << QStringLiteral("SLIM") << 403;
    QTest::newRow("missing-file") << QByteArray("POST") << upload << QStringLiteral("CLASSIC") << -1;
    QTest::newRow("abort-upload") << QByteArray("POST") << upload << QStringLiteral("SLIM") << 0;
    QTest::newRow("abort-cape") << QByteArray("PUT") << cape << QStringLiteral("synthetic-cape") << 0;
}

void ClassicWorkflowTest::skinProfileRequests()
{
    QFETCH(QByteArray, method);
    QFETCH(QString, endpoint);
    QFETCH(QString, value);
    QFETCH(int, status);
    SkinLoopback loop;
    QVERIFY(loop.listen());
    loop.hold = status == 0;
    loop.status = status > 0 ? status : 204;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto png = skinFixturePng(Qt::darkGreen);
    QVERIFY(!png.isEmpty());
    QFile file(root.filePath(QStringLiteral("本地 fixture.png")));
    if (status != -1) {
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(png), png.size());
        file.close();
    }
    const QString token = QStringLiteral("n06-synthetic-only");
    Net::Request::Ptr request;
    if (method == "POST")
        request = makeSkinUploadRequest(token, file.fileName(), value);
    else if (endpoint.contains("/capes/"))
        request = makeCapeChangeRequest(token, value);
    else
        request = makeSkinDeleteRequest(token);
    QVERIFY(request);
    QCOMPARE(request->getState(), Task::State::Inactive);
    QCOMPARE(request->url(), QUrl("https://api.minecraftservices.com" + endpoint));
    // Check the original destination as data only. Replace both the initial and retry URL before start().
    request->setUrl(loop.url(endpoint));
    QCOMPARE(request->downloadUrls(), QList<QUrl>{ loop.url(endpoint) });
    struct LocalOnly final : QNetworkAccessManager {
        QUrl allowed;
        int calls = 0;
        bool valid = true;
        QNetworkReply* createRequest(Operation op, const QNetworkRequest& input, QIODevice* body) override
        {
            ++calls;
            valid &= input.url() == allowed;
            QNetworkRequest local(input);
            local.setUrl(allowed);
            local.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            return QNetworkAccessManager::createRequest(op, local, body);
        }
    };
    const auto network = makeShared<LocalOnly>();
    network->allowed = loop.url(endpoint);
    network->setProxy(QNetworkProxy::NoProxy);
    request->setNetwork(network);
    QSignalSpy done(request.get(), &Task::finished), success(request.get(), &Task::succeeded);
    QSignalSpy failure(request.get(), &Task::failed), canceled(request.get(), &Task::aborted);
    request->start();
    if (loop.hold) {
        QTRY_COMPARE_WITH_TIMEOUT(loop.received.size(), 1, 2500);
        QVERIFY(request->isRunning());
        QVERIFY(request->abort());
        QVERIFY(request->abort());
    }
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QCOMPARE(success.count(), status >= 200 && status < 300 ? 1 : 0);
    QCOMPARE(failure.count(), status < 0 || status >= 400 ? 1 : 0);
    QCOMPARE(canceled.count(), status == 0 ? 1 : 0);
    QVERIFY(loop.valid && network->valid);
    if (status == -1) {
        QCOMPARE(network->calls, 0);
        QVERIFY(loop.received.isEmpty());
        QVERIFY(request->failReason().contains(file.fileName()));
        return;
    }
    if (status > 0)
        QCOMPARE(request->replyStatusCode(), status);
    else
        QCOMPARE(request->getState(), Task::State::AbortedByUser);
    QCOMPARE(network->calls, 1);
    QCOMPARE(loop.received.size(), 1);
    const auto message = loop.received.first();
    QCOMPARE(message.method, method);
    QCOMPARE(message.path, endpoint);
    QCOMPARE(message.headers.value("authorization"), QByteArray("Bearer n06-synthetic-only"));
    const auto type = message.headers.value("content-type");
    if (method == "POST") {
        QVERIFY(type.startsWith("multipart/form-data;") && type.contains("boundary="));
        auto boundary = type.mid(type.indexOf("boundary=") + 9).trimmed();
        boundary.replace("\"", "");
        QVERIFY(!boundary.isEmpty());
        const auto delimiter = "--" + boundary;
        const auto parts = message.body.split('\n');
        QCOMPARE(parts.first().trimmed(), delimiter);
        QCOMPARE(message.body.count(delimiter), 3);
        QVERIFY(message.body.endsWith(delimiter + "--\r\n"));
        QVERIFY(message.body.contains("name=\"file\"; filename=\"skin.png\""));
        QVERIFY(message.body.toLower().contains("content-type: image/png"));
        QVERIFY(message.body.contains("\r\n\r\n" + png + "\r\n" + delimiter));
        QVERIFY(message.body.contains("name=\"variant\"\r\n\r\n" + value.toUtf8() + "\r\n" + delimiter));
        QVERIFY(!message.body.contains(file.fileName().toUtf8()));
    } else if (method == "PUT") {
        QCOMPARE(type, QByteArray("application/json"));
        const QJsonObject expected{ { "capeId", value } };
        QVERIFY(QJsonDocument::fromJson(message.body).object() == expected);
    } else {
        QVERIFY(message.body.isEmpty());
    }
    if (status == 403 || loop.hold) {
        // Restart the same object: a consumed multipart device must not be reused.
        loop.hold = false;
        loop.status = 204;
        request->start();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 5000);
        QCOMPARE(success.count(), 1);
        QCOMPARE(failure.count() + canceled.count(), 1);
        QCOMPARE(request->replyStatusCode(), 204);
        QCOMPARE(loop.received.size(), 2);
        QCOMPARE(loop.received.last().method, method);
        QCOMPARE(loop.received.last().path, endpoint);
        if (method == "POST")
            QVERIFY(loop.received.last().body.contains("\r\n\r\n" + png + "\r\n"));
        else
            QCOMPARE(loop.received.last().body, message.body);
    }
}

void ClassicWorkflowTest::skinListNotificationsAndPersistence()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto library = root.filePath("library");
    const auto account = MinecraftAccount::createOffline("N06Fixture");
    const QString sourceUrl = QStringLiteral("http://127.0.0.1/fixture/skin");
    account->accountData()->minecraftProfile.skin.url = sourceUrl;
    {
        SkinList list(nullptr, library, account);
        list.stopWatching();  // assert synchronous notifications, not later directory resets
        QAbstractItemModelTester tester(&list, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(list.rowCount(), 0);
        QSignalSpy resets(&list, &QAbstractItemModel::modelReset);
        QSignalSpy inserted(&list, &QAbstractItemModel::rowsInserted);
        QSignalSpy changed(&list, &QAbstractItemModel::dataChanged);
        QSignalSpy removed(&list, &QAbstractItemModel::rowsRemoved);
        const auto path = QDir(library).filePath("fixture.png");
        QImage texture(64, 64, QImage::Format_ARGB32);
        texture.fill(Qt::blue);
        QVERIFY(texture.save(path));
        SkinModel skin(path);
        QVERIFY(skin.isValid());
        skin.setURL(sourceUrl);
        list.updateSkin(&skin);
        QCOMPARE(inserted.count(), 1);
        QVERIFY(!inserted.first().at(0).toModelIndex().isValid());
        QCOMPARE(inserted.first().at(1).toInt(), 0);
        QCOMPARE(inserted.first().at(2).toInt(), 0);
        QCOMPARE(list.rowCount(), 1);
        QCOMPARE(list.getSelectedAccountSkin(), 0);
        const auto index = list.index(0, 0);
        QPersistentModelIndex persistent(index);
        QCOMPARE(index.data(Qt::SizeHintRole).toSize(), QSize(100, 66));
        const auto classic = index.data(Qt::DecorationRole).value<QImage>();
        QVERIFY(!classic.isNull());
        skin.setModel(SkinModel::SLIM);
        skin.setCapeId("cape-local");
        list.updateSkin(&skin);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.first().at(0).toModelIndex(), index);
        QCOMPARE(changed.first().at(1).toModelIndex(), index);
        QVERIFY(index.data(Qt::DecorationRole).value<QImage>() != classic);
        QCOMPARE(inserted.count(), 1);
        QVERIFY(list.skin("fixture"));
        QCOMPARE(list.skin("fixture")->getCapeId(), QStringLiteral("cape-local"));
        QVERIFY(list.setData(index, "renamed", Qt::EditRole));
        QCOMPARE(changed.count(), 2);
        const auto roles = changed.last().at(2).value<QList<int>>();
        for (auto role : { Qt::DisplayRole, Qt::EditRole, Qt::UserRole, Qt::ToolTipRole }) {
            QVERIFY(roles.contains(role));
            QCOMPARE(persistent.data(role).toString(), QStringLiteral("renamed"));
        }
        QVERIFY(!list.setData(index, "ignore", Qt::DisplayRole));
        QVERIFY(list.setData(index, "renamed", Qt::EditRole));
        QCOMPARE(changed.count(), 2);
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(!list.deleteSkin("not-present", false));
        QCOMPARE(removed.count(), 0);
        QCOMPARE(resets.count(), 0);
    }
    SkinList reopened(nullptr, library, account);
    reopened.stopWatching();
    QCOMPARE(reopened.rowCount(), 1);
    auto* restored = reopened.skin("renamed");
    QVERIFY(restored);
    QCOMPARE(restored->getModelString(), QStringLiteral("SLIM"));
    QCOMPARE(restored->getCapeId(), QStringLiteral("cape-local"));
    QCOMPARE(restored->getURL(), sourceUrl);
    const auto path = restored->getPath();
    QPersistentModelIndex before(reopened.index(0, 0));
    QSignalSpy removed(&reopened, &QAbstractItemModel::rowsRemoved);
    QVERIFY(reopened.deleteSkin("renamed", false));
    QCOMPARE(removed.count(), 1);
    QVERIFY(!removed.first().at(0).toModelIndex().isValid());
    QCOMPARE(removed.first().at(1).toInt(), 0);
    QCOMPARE(removed.first().at(2).toInt(), 0);
    QVERIFY(!before.isValid() && !QFileInfo::exists(path));
    QCOMPARE(reopened.rowCount(), 0);
    QFile manifest(QDir(library).filePath("index.json"));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const auto skins = QJsonDocument::fromJson(manifest.readAll()).object().value("skins");
    QVERIFY(skins.isArray() && skins.toArray().isEmpty());
}

void ClassicWorkflowTest::skinSyntheticProfileAndTextures()
{
    SkinLoopback loop;
    QVERIFY(loop.listen());
    loop.images.insert("/skin.png", skinFixturePng(Qt::blue));
    loop.images.insert("/cape.png", skinFixturePng(Qt::green, 32));
    QVERIFY(!loop.images.value("/skin.png").isEmpty() && !loop.images.value("/cape.png").isEmpty());
    // Feed the production username-import parser a session response, not a live username lookup.
    const QJsonObject skin{ { "url", loop.url("/skin.png").toString() }, { "metadata", QJsonObject{ { "model", "slim" } } } };
    const QJsonObject cape{ { "url", loop.url("/cape.png").toString() } };
    const QJsonObject textures{ { "SKIN", skin }, { "CAPE", cape } };
    const auto payload = QJsonDocument(QJsonObject{ { "textures", textures } }).toJson(QJsonDocument::Compact).toBase64();
    const QJsonObject property{ { "name", "textures" }, { "value", QString::fromLatin1(payload) } };
    QJsonObject profile{ { "id", "0123456789ab4def8123456789abcdef" }, { "name", "N06Fixture" },
                         { "properties", QJsonArray{ property } } };
    auto bytes = QJsonDocument(profile).toJson();
    AccountData data;
    data.type = AccountType::Yggdrasil;  // in-memory only; no credentials, registration or refresh
    auto& parsed = data.minecraftProfile;
    QVERIFY(Parsers::parseMinecraftProfileMojang(bytes, parsed));
    QCOMPARE(parsed.skin.variant.toUpper(), QStringLiteral("SLIM"));
    QCOMPARE(parsed.skin.url, loop.url("/skin.png").toString());
    QCOMPARE(parsed.currentCape, QStringLiteral("cape"));
    QCOMPARE(parsed.capes.value(parsed.currentCape).url, loop.url("/cape.png").toString());
    Cape inactive;
    inactive.url = loop.url("/not-selected.png").toString();
    inactive.data = "unchanged";
    parsed.capes.insert("inactive", inactive);
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto restore = qScopeGuard([&] { network->setProxy(proxy); });
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", loop.server.serverPort()));
    GetSkinStep step(&data);
    QSignalSpy done(&step, &AuthStep::finished);
    step.perform();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QCOMPARE(done.first().at(0).value<AccountTaskState>(), AccountTaskState::STATE_WORKING);
    QCOMPARE(parsed.skin.data, loop.images.value("/skin.png"));
    QCOMPARE(parsed.capes.value("cape").data, loop.images.value("/cape.png"));
    QCOMPARE(parsed.capes.value("inactive").data, QByteArray("unchanged"));
    QCOMPARE(loop.received.size(), 2);
    QVERIFY(loop.valid);
    for (const auto& msg : loop.received) {
        QCOMPARE(msg.method, QByteArray("GET"));
        QVERIFY(loop.images.contains(msg.path) && !msg.headers.contains("authorization"));
    }
    AccountData empty;
    empty.type = AccountType::Offline;
    GetSkinStep noTexture(&empty);
    QSignalSpy skipped(&noTexture, &AuthStep::finished);
    noTexture.perform();
    QCOMPARE(skipped.count(), 1);
    QCOMPARE(loop.received.size(), 2);
    profile.insert("properties", QJsonArray{ QJsonObject{ { "name", "textures" }, { "value", "!!!" } } });
    bytes = QJsonDocument(profile).toJson();
    MinecraftProfile rejected = parsed;
    const auto invalid = Parsers::parseMinecraftProfileMojang(bytes, rejected);
    QVERIFY(!invalid && invalid.error().contains("Base64"));
    QCOMPARE(rejected.skin.data, parsed.skin.data);
    QCOMPARE(rejected.currentCape, parsed.currentCape);

    // No texture property, default model and broken texture data are distinct.
    profile.insert("properties", QJsonArray{});
    QVERIFY(Parsers::parseMinecraftProfileMojang(QJsonDocument(profile).toJson(), rejected));
    QVERIFY(rejected.skin.url.isEmpty() && rejected.capes.isEmpty() && rejected.currentCape.isEmpty());
    auto sessionWith = [&profile](const QJsonObject& map) {
        const auto encoded = QJsonDocument(QJsonObject{ { "textures", map } }).toJson().toBase64();
        profile.insert("properties", QJsonArray{ QJsonObject{ { "name", "textures" }, { "value", QString::fromLatin1(encoded) } } });
        return QJsonDocument(profile).toJson();
    };
    QVERIFY(Parsers::parseMinecraftProfileMojang(sessionWith({}), rejected));
    QVERIFY(rejected.skin.url.startsWith("https://textures.minecraft.net/texture/"));
    const auto defaultUrl = rejected.skin.url;
    QVERIFY(!Parsers::parseMinecraftProfileMojang(sessionWith({ { "SKIN", 42 } }), rejected));
    QVERIFY(!Parsers::parseMinecraftProfileMojang(sessionWith({ { "SKIN", QJsonObject{} } }), rejected));
    QCOMPARE(rejected.skin.url, defaultUrl);
    const QJsonObject classicSkin{ { "url", "http://textures.minecraft.net/texture/test" } };
    QVERIFY(Parsers::parseMinecraftProfileMojang(sessionWith({ { "SKIN", classicSkin } }), rejected));
    QCOMPARE(rejected.skin.url, QStringLiteral("https://textures.minecraft.net/texture/test"));
    QCOMPARE(rejected.skin.variant, QStringLiteral("CLASSIC"));

    const QByteArray noSkin = R"({"id":"player","name":"Fixture","skins":[],"capes":[]})";
    QVERIFY(Parsers::parseMinecraftProfile(noSkin, rejected));
    QVERIFY(rejected.skin.url.isEmpty());
    const QByteArray badSkin = R"({"id":"player","name":"Fixture","skins":[{"state":"ACTIVE"}]})";
    QVERIFY(!Parsers::parseMinecraftProfile(badSkin, rejected));
    MinecraftEntitlement entitlement;
    QVERIFY(!Parsers::parseMinecraftEntitlements(R"({"items":false})", entitlement));
    QVERIFY(Parsers::parseMinecraftEntitlements(R"({"items":[]})", entitlement));
    QVERIFY(!entitlement.canPlayMinecraft && !entitlement.ownsMinecraft);
}

void ClassicWorkflowTest::skinClassicCapePreviewAndUrlImport()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QVERIFY(QDir(root.path()).mkdir("capes"));
    SkinLoopback loop;
    QVERIFY(loop.listen());
    const auto full = skinFixturePng(Qt::red);
    const auto legacy = skinFixturePng(Qt::blue, 32);
    QVERIFY(!full.isEmpty() && !legacy.isEmpty());
    loop.images.insert("/sample.PNG", full);
    loop.images.insert("/bad.png", "not a PNG");
    loop.images.insert("/wrong.png", skinFixturePng(Qt::yellow, 48));
    loop.images.insert("/cancel.png", full);
    const auto account = MinecraftAccount::createOffline("N06Preview");
    auto& profile = account->accountData()->minecraftProfile;
    Cape embedded;
    embedded.id = "embedded";
    embedded.alias = "Embedded";
    embedded.data = skinFixturePng(Qt::green, 32);
    profile.capes.insert(embedded.id, embedded);
    Cape cached;
    cached.id = "cached";
    cached.alias = "Cached";
    profile.capes.insert(cached.id, cached);
    QFile cachedFile(root.filePath("capes/cached.png"));
    QVERIFY(cachedFile.open(QIODevice::WriteOnly));
    QCOMPARE(cachedFile.write(legacy), legacy.size());
    cachedFile.close();
    auto* settings = APPLICATION->settings();
    const auto dir = settings->get("SkinsDir");
    const auto backend = settings->get("DownloadBackend");
    const auto aria = settings->get("Aria2Enabled");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto key = (BuildConfig.LAUNCHER_ENVNAME + "_DISABLE_GLVULKAN").toUtf8();
    const auto oldGL = qgetenv(key.constData());
    auto restore = qScopeGuard([&] {
        settings->set("SkinsDir", dir);
        settings->set("DownloadBackend", backend);
        settings->set("Aria2Enabled", aria);
        settings->set("NetworkRetryLimit", retries);
        network->setProxy(proxy);
        if (oldGL.isNull())
            qunsetenv(key.constData());
        else
            qputenv(key.constData(), oldGL);
    });
    QVERIFY(qputenv(key.constData(), "1"));
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", loop.server.serverPort()));
    QVERIFY(settings->set("SkinsDir", root.path()));
    QVERIFY(settings->set("DownloadBackend", 0));
    QVERIFY(settings->set("Aria2Enabled", false));
    QVERIFY(settings->set("NetworkRetryLimit", 0));
    QCOMPARE(QDir(settings->get("SkinsDir").toString()).canonicalPath(), QDir(root.path()).canonicalPath());
    SkinManageDialog dialog(nullptr, account);
    auto* view = dialog.findChild<QListView*>("listView");
    auto* list = view ? qobject_cast<SkinList*>(view->model()) : nullptr;
    auto* url = dialog.findChild<QLineEdit*>("urlLine");
    auto* importButton = dialog.findChild<QPushButton*>("urlBtn");
    auto* combo = dialog.findChild<QComboBox*>("capeCombo");
    auto* preview = dialog.findChild<QLabel*>("capeImage");
    auto* elytra = dialog.findChild<QCheckBox*>("elytraCB");
    auto* classic = dialog.findChild<QRadioButton*>("steveBtn");
    auto* slim = dialog.findChild<QRadioButton*>("alexBtn");
    QVERIFY(list && url && importButton && combo && preview && elytra && classic && slim);
    list->stopWatching();
    QCOMPARE(list->rowCount(), 0);
    QCOMPARE(combo->count(), 3);
    const int inMemory = combo->findData(embedded.id);
    const int onDisk = combo->findData(cached.id);
    QVERIFY(inMemory > 0 && onDisk > 0 && inMemory != onDisk);
    QVERIFY(!combo->itemIcon(inMemory).isNull() && !combo->itemIcon(onDisk).isNull());
    QCOMPARE(dialog.capes().value(embedded.id).pixelColor(1, 1), QColor(Qt::green));
    QCOMPARE(dialog.capes().value(cached.id).pixelColor(1, 1), QColor(Qt::blue));
    QVERIFY(loop.received.isEmpty());
    const auto import = [&](const QString& path) {
        url->setText(loop.url(path).toString());
        importButton->click();
    };
    import("/sample.PNG");
    QVERIFY(url->text().isEmpty());
    QCOMPARE(list->rowCount(), 1);
    loop.images["/sample.PNG"] = legacy;
    import("/sample.PNG");
    QCOMPARE(list->rowCount(), 2);
    QVERIFY(list->skin("sample") && list->skin("sample1"));
    QCOMPARE(list->skin("sample")->getTexture().pixelColor(8, 8), QColor(Qt::red));
    QCOMPARE(list->skin("sample1")->getTexture().pixelColor(8, 8), QColor(Qt::blue));
    QCOMPARE(list->skin("sample1")->getTexture().size(), QSize(64, 64));
    for (const auto& path : { QStringLiteral("/bad.png"), QStringLiteral("/wrong.png") }) {
        import(path);
        QCOMPARE(url->text(), loop.url(path).toString());
        auto* error = dialog.findChild<QMessageBox*>();
        QVERIFY(error && error->isVisible() && error->icon() == QMessageBox::Critical);
        error->accept();
        error->deleteLater();
        QCoreApplication::sendPostedEvents(error, QEvent::DeferredDelete);
        QCOMPARE(list->rowCount(), 2);
        QVERIFY(!QFileInfo::exists(root.filePath(path.mid(1))));
    }
    // ProgressDialog hides its skip button here. Abort the actual in-flight NetJob, not the dialog.
    loop.hold = true;
    bool canceled = false;
    int aborted = 0;
    QTimer cancel;
    connect(&cancel, &QTimer::timeout, &cancel, [&] {
        if (loop.received.isEmpty() || loop.received.last().path != "/cancel.png")
            return;
        auto* progress = dialog.findChild<ProgressDialog*>();
        auto* job = progress ? qobject_cast<NetJob*>(progress->getTask()) : nullptr;
        if (job && job->isRunning()) {
            cancel.stop();
            connect(job, &Task::aborted, &cancel, [&] { ++aborted; });
            canceled = job->abort();
        }
    });
    cancel.start(5);
    import("/cancel.png");
    cancel.stop();
    QVERIFY(canceled);
    QCOMPARE(aborted, 1);
    QCOMPARE(url->text(), loop.url("/cancel.png").toString());
    QCOMPARE(list->rowCount(), 2);
    QVERIFY(!QFileInfo::exists(root.filePath("cancel.png")));
    QCOMPARE(loop.received.size(), 5);
    QVERIFY(loop.valid);
    for (const auto& message : loop.received) {
        QCOMPARE(message.method, QByteArray("GET"));
        QVERIFY(!message.headers.contains("authorization"));
    }
    view->setCurrentIndex(list->index(list->getSkinIndex("sample"), 0));
    QVERIFY(dialog.getSelectedSkin() && dialog.getSelectedSkin()->name() == "sample");
    QSignalSpy toggled(classic, &QRadioButton::toggled);
    QSignalSpy capeSelection(combo, &QComboBox::currentIndexChanged);
    slim->click();
    QCOMPARE(toggled.count(), 1);
    QCOMPARE(dialog.getSelectedSkin()->getModel(), SkinModel::SLIM);
    combo->setCurrentIndex(inMemory);
    QCOMPARE(dialog.getSelectedSkin()->getCapeId(), embedded.id);
    QVERIFY(!preview->pixmap().isNull());
    QCOMPARE(preview->pixmap().toImage().pixelColor(0, 0), QColor(Qt::green));
    elytra->click();
    QCOMPARE(dialog.getSelectedSkin()->getCapeId(), embedded.id);
    elytra->click();
    combo->setCurrentIndex(onDisk);
    QCOMPARE(preview->pixmap().toImage().pixelColor(0, 0), QColor(Qt::blue));
    combo->setCurrentIndex(0);
    QCOMPARE(capeSelection.count(), 3);
    QVERIFY(preview->pixmap().isNull() && dialog.getSelectedSkin()->getCapeId().isEmpty());
    classic->click();
    QCOMPARE(dialog.getSelectedSkin()->getModel(), SkinModel::CLASSIC);
    QVERIFY(profile.currentCape.isEmpty() && profile.skin.data.isEmpty());
    dialog.reject();  // never call accept/reset: both would enqueue a real account refresh
}
