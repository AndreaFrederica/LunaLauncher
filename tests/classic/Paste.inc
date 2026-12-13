// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::pasteLoopback_data()
{
    QTest::addColumn<int>("service");
    QTest::addColumn<QString>("scenario");
    const auto add = [](int number, const char* name) {
        const auto tag = QByteArray::number(number) + '-' + name;
        QTest::newRow(tag.constData()) << number << QString::fromLatin1(name);
    };
    for (int i = 0; i < 4; ++i) {
        add(i, "default");
        add(i, "custom");
        add(i, "cancel");
    }
    add(0, "bad-link");
    add(0, "retry");
    add(0, "clamp-low");
    add(1, "bad-json");
    add(1, "blank-key");
    add(1, "http-202");
    add(1, "long-other");
    add(1, "file");
    add(2, "service-error");
    add(2, "no-id");
    add(2, "no-status");
    add(2, "settings");
    add(3, "service-error");
    add(3, "wrong-success-type");
    add(3, "bad-link");
    add(3, "http-503");
    add(3, "clamp-high");
    add(3, "long-limit");
    add(3, "long-over");
    add(3, "long-keep");
    add(3, "gzip");
    add(3, "gzip-limit");
    add(3, "preflight");
    add(3, "gui-decline");
    add(3, "gui-cancel");
    add(3, "gui-truncate");
    add(3, "gui-keep");
    add(3, "gui-error");
}

void ClassicWorkflowTest::pasteLoopback()
{
    QFETCH(int, service);
    QFETCH(QString, scenario);
    const bool gui = scenario.startsWith("gui-");
    const bool guiSuccess = scenario == "gui-truncate" || scenario == "gui-keep";
    if (guiSuccess && QApplication::platformName() != "offscreen" && QApplication::platformName() != "minimal")
        QSKIP("Use QT_QPA_PLATFORM=offscreen to avoid replacing the desktop clipboard");
    const PasteUpload::Type type(service);
    const QStringList names{ "0x0.st", "hastebin", "paste.gg", "mclo.gs" };
    const QStringList bases{ "https://0x0.st", "https://hst.sh", "https://paste.gg", "https://api.mclo.gs" };
    const QStringList paths{ "", "/documents", "/api/v1/pastes", "/1/log" };
    QCOMPARE(type.toInt(), service);
    QCOMPARE(type.toString(), names.at(service));
    QCOMPARE(type.defaultBase(), bases.at(service));
    QCOMPARE(type.endpointPath(), paths.at(service));

    // The regular application manager must never reach the Internet, even if routing regresses.
    QTcpServer deny;
    deny.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(deny.listen(QHostAddress::LocalHost));
    QSignalSpy blocked(&deny, &QTcpServer::newConnection);
    connect(&deny, &QTcpServer::newConnection, &deny, [&] {
        while (auto* socket = deny.nextPendingConnection())
            socket->abort();
    });
    QTemporaryDir store;
    QVERIFY(store.isValid());
    auto* instances = APPLICATION->instances();
    const auto stores = instances->instanceDirectories();
    const bool fromFile = scenario == "file" || scenario.startsWith("gzip");
    auto appNetwork = APPLICATION->network();
    const auto previousProxy = appNetwork->proxy();
    auto* settings = APPLICATION->settings();
    const auto retries = settings->get("NetworkRetryLimit");
    const auto manual = settings->get("NumberOfManualRetries");
    const auto oldType = settings->get("PastebinType");
    const auto oldBase = settings->get("PastebinCustomAPIBase");
    const auto restore = qScopeGuard([&] {
        if (fromFile)
            instances->setPrismStores(stores);
        settings->set("NetworkRetryLimit", retries);
        settings->set("NumberOfManualRetries", manual);
        settings->set("PastebinType", oldType);
        settings->set("PastebinCustomAPIBase", oldBase);
        appNetwork->setProxy(previousProxy);
    });
    appNetwork->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", deny.serverPort()));
    QCOMPARE(appNetwork->proxy().type(), QNetworkProxy::HttpProxy);
    QCOMPARE(appNetwork->proxy().hostName(), QStringLiteral("127.0.0.1"));
    QCOMPARE(appNetwork->proxy().port(), deny.serverPort());
    settings->set("NetworkRetryLimit", scenario == "retry" ? 1 : 0);
    settings->set("NumberOfManualRetries", 0);

    // Explicit expected replacements: do not use the production anonymizer or form encoder as the oracle.
    const QString special = QStringLiteral("+ &=%2F#? 雪\r\n");
    QString content = special + QStringLiteral("C:\\Users\\N05Win\\a C:/Users/N05Slash/b /home/N05Linux/c /Users/N05Mac/d\n"
                                               "(Session ID is N05Session)\nnew refresh token: \"N05Refresh\"\n\"device_code\" :  \"N05Device\"\nEND");
    QString expected = special + QStringLiteral("C:\\Users\\********\\a C:/Users/********/b /home/********/c /Users/********/d\n"
                                                "(Session ID is <SESSION_TOKEN>)\nnew refresh token: \"<TOKEN>\"\n\"device_code\" :  \"<DEVICE_CODE>\"\nEND");
    const bool truncate = scenario != "long-keep";
    const bool shortened = scenario == "long-over" || scenario == "gui-truncate";
    const bool longLog = scenario.startsWith("long-") || guiSuccess || scenario == "gui-cancel";
    QString head, tail;
    if (longLog) {
        const int count = scenario == "long-limit" ? 25000 : 25001;
        QStringList lines;
        lines.reserve(count);
        for (int i = 0; i < count; ++i)
            lines.append(QString::number(i));
        lines[0] = "HEAD";
        lines[10000] = "OMIT-MIDDLE";
        lines.last() = QStringLiteral("CRASH +&% 雪");
        content = lines.join('\n');
        expected = content;
        head = lines.mid(0, 10000).join('\n');
        tail = lines.mid(count - 14900).join('\n');
    }
    const bool direct = scenario == "default";
    const bool cancelled = scenario == "cancel";
    const bool preflight = scenario == "preflight" || scenario == "gzip-limit" || scenario == "gui-decline" || scenario == "gui-cancel";
    const bool failure = cancelled || scenario.startsWith("bad-") || scenario.startsWith("http-") || scenario.startsWith("no-")
                         || scenario == "blank-key" || scenario == "service-error" || scenario == "wrong-success-type";
    const auto started = QDateTime::currentDateTimeUtc();
    LauncherApi api;
    QList<QByteArray> bodies, types, requestLines;
    int cancellations = 0;
    bool framingOk = true;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const auto origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    const auto custom = origin + "/n05/custom";
    const auto base = direct ? bases.at(service) : custom;
    const auto endpoint = direct && service == 2 ? QStringLiteral("https://api.paste.gg/v1/pastes") : base + paths.at(service);
    const auto path = direct ? (service == 0 ? QStringLiteral("/") : QUrl(endpoint).path()) : QUrl(endpoint).path();
    const QUrl localUrl(origin + path);
    const QStringList links{ "https://paste.invalid/zero", base + "/abc", base + "/p/anonymous/p42", "https://paste.invalid/mc" };
    const QList<QByteArray> replies{ "  https://paste.invalid/zero\r\n", R"({"key":" abc "})",
                                     R"({"status":"success","result":{"id":" p42 "}})",
                                     R"({"success":true,"url":" https://paste.invalid/mc "})" };
    QByteArray response = replies.at(service);
    if (scenario == "bad-link") response = service == 0 ? "file:///bad" : R"({"success":true,"url":"javascript:bad"})";
    if (scenario == "bad-json") response = "{";
    if (scenario == "blank-key") response = R"({"key":" "})";
    if (scenario == "no-id") response = R"({"status":"success","result":{}})";
    if (scenario == "no-status") response = R"({"result":{"id":"p42"}})";
    if (scenario == "wrong-success-type") response = R"({"success":"true","url":"https://paste.invalid/mc"})";
    if (scenario == "service-error")
        response = service == 2 ? R"({"status":"error","error":"N05Code","message":"N05Rejected"})"
                                : R"({"success":false,"error":"N05Rejected"})";
    // As in N07, assemble a complete binary-safe POST across readyRead events before answering.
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
                bool ok = false;
                const auto length = header("content-length").toInt(&ok);
                if (!ok || length < 0 || length > 1024 * 1024) {
                    framingOk = false;
                    socket->abort();
                    return;
                }
                if (buffer.size() < end + 4 + length)
                    return;
                requestLines.append(headers.first().trimmed());
                types.append(header("content-type"));
                bodies.append(buffer.mid(end + 4));
                framingOk &= bodies.last().size() == length && header("authorization").isEmpty() && header("cookie").isEmpty();
                QByteArray code = service == 2 ? "201 Created" : "200 OK";
                if (scenario == "http-202") code = "202 Accepted";
                if (scenario == "http-503" || scenario == "gui-error" || (scenario == "retry" && bodies.size() == 1)) code = "503 Service Unavailable";
                socket->write("HTTP/1.1 " + code + "\r\nConnection: close\r\nContent-Length: " + QByteArray::number(response.size())
                              + "\r\n\r\n" + (cancelled ? response.left(2) : response));
                if (cancelled)
                    QTimer::singleShot(20, &server, [&] { ++cancellations; api.cancelCurrent(); });
                else
                    socket->disconnectFromHost();
            });
        }
    });

    struct LocalNetwork final : QNetworkAccessManager {
        QUrl target;
        bool valid = true;
        int posts = 0;
        QNetworkReply* createRequest(Operation op, const QNetworkRequest& input, QIODevice* body) override
        {
            valid &= op == PostOperation && input.url() == target;
            QNetworkRequest local(input);
            local.setUrl(target); // Even a misrouted request can only reach the fixture.
            local.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
            ++posts;
            return QNetworkAccessManager::createRequest(op, local, body);
        }
    };
    const auto network = makeShared<LocalNetwork>();
    network->target = localUrl;
    network->setProxy(QNetworkProxy::NoProxy);
    struct Interaction final : UserInteraction {
        std::function<void()> onStatus;
        void status(const QString&) override { onStatus(); }
        void deviceCode(const QString&, const QString&, int) override {}
        std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
        std::optional<int> select(const QString&, const QJsonArray&) override { return std::nullopt; }
    } interaction;
    int aborted = 0, terminals = 0;
    bool routed = false, routeOk = true;
    // NetJob reports status before the child starts. API cases already use a loopback base.
    interaction.onStatus = [&] {
        auto* job = qobject_cast<NetJob*>(api.currentTask());
        if (!job || routed)
            return;
        job->setAskRetry(false);
        const auto tasks = job->getSubTasks();
        auto* request = qobject_cast<Net::Request*>(tasks.value(0));
        if (!request)
            return;
        routed = true;
        routeOk = tasks.size() == 1 && request->getState() == Task::State::Inactive && request->url() == localUrl;
        request->setNetwork(network);
        request->setUrl(localUrl);
        connect(request, &Task::aborted, &server, [&] { ++aborted; });
        connect(job, &Task::finished, &server, [&] { ++terminals; });
    };
    bool timedOut = false;
    QTimer deadline;
    connect(&deadline, &QTimer::timeout, &server, [&] { timedOut = true; api.cancelCurrent(); });
    if (gui) {
        // This listener is also the only permitted HTTP proxy. It only answers locally; it never forwards.
        appNetwork->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", server.serverPort()));
        settings->set("PastebinType", service);
        settings->set("PastebinCustomAPIBase", custom + "///");
        const bool oldDialogs = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        const auto resetDialogs = qScopeGuard([&] {
            QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, oldDialogs);
            if (guiSuccess)
                QApplication::clipboard()->clear();
        });
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QWidget parent;
        int prompts = 0, notices = 0;
        bool valid = true;
        QTimer responder;
        connect(&responder, &QTimer::timeout, &parent, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box)
                return;
            valid &= box->parentWidget() == &parent;
            if (box->icon() == QMessageBox::Information) {
                ++notices;
                valid &= box->text().contains(links.at(service));
                box->accept();
                return;
            }
            ++prompts;
            valid &= box->icon() == QMessageBox::Warning && box->defaultButton() && box->defaultButton() == box->button(QMessageBox::No);
            auto answer = QMessageBox::No;
            if (prompts == 1) {
                valid &= box->text().contains("N05 fixture") && box->text().contains("127.0.0.1");
                if (scenario != "gui-decline")
                    answer = QMessageBox::Yes;
            } else {
                valid &= prompts == 2 && box->button(QMessageBox::Cancel) && box->text().contains("25001")
                         && box->text().contains("10000") && box->text().contains("14900");
                if (scenario == "gui-cancel") answer = QMessageBox::Cancel;
                if (scenario == "gui-truncate") answer = QMessageBox::Yes;
            }
            if (auto* button = box->button(answer))
                button->click();
            else {
                valid = false;
                box->reject();
            }
        });
        responder.start(20);
        const auto result = GuiUtil::uploadPaste(QStringLiteral("N05 fixture"), content, &parent);
        responder.stop();
        QVERIFY(valid);
        QCOMPARE(prompts, longLog ? 2 : 1);
        QCOMPARE(notices, guiSuccess ? 1 : 0);
        if (scenario == "gui-error") {
            QVERIFY(!result && !result.error().isEmpty());
        } else if (guiSuccess) {
            QVERIFY(result && result->has_value());
            QCOMPARE(**result, links.at(service));
            QCOMPARE(QApplication::clipboard()->text(), links.at(service));
        } else {
            QVERIFY(result && !result->has_value());
        }
    } else if (direct) {
        // Verify default routing without ever starting a request against the default host.
        auto [request, link] = type.make(content, {});
        QVERIFY(request && link && link->isEmpty());
        QCOMPARE(request->url(), QUrl(endpoint));
        request->setUrl(localUrl);
        request->setNetwork(network);
        QCOMPARE(request->url(), localUrl);
        QSignalSpy done(request.get(), &Task::finished);
        request->start();
        QTRY_VERIFY_WITH_TIMEOUT(request->isFinished(), 10000);
        QCOMPARE(done.count(), 1);
        QVERIFY2(request->wasSuccessful(), qPrintable(request->failReason()));
        QCOMPARE(*link, links.at(service));
    } else {
        settings->set("PastebinType", scenario == "settings" ? service : (service + 1) % 4);
        settings->set("PastebinCustomAPIBase", scenario == "settings" ? custom + "///" : origin + "/wrong");
        QJsonObject params{ { "content", content }, { "truncate", truncate } };
        if (scenario != "settings") {
            params.insert("pasteType", scenario == "clamp-low" ? -1 : (scenario == "clamp-high" ? 42 : service));
            params.insert("baseUrl", custom + "///");
        }
        if (fromFile) {
            const QString id = QStringLiteral("N05-loopback");
            QVERIFY(QDir(store.path()).mkdir(id));
            const QDir root(store.filePath(id));
            QFile cfg(root.filePath("instance.cfg"));
            QVERIFY(cfg.open(QIODevice::WriteOnly));
            QVERIFY(cfg.write("[General]\nInstanceType=OneSix\nname=N05 loopback\n") > 0);
            cfg.close();
            QFile pack(root.filePath("mmc-pack.json"));
            QVERIFY(pack.open(QIODevice::WriteOnly));
            QVERIFY(pack.write(R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21.1"}]})") > 0);
            pack.close();
            instances->setPrismStores({ store.path() });
            auto* instance = instances->getInstanceById(id);
            QVERIFY(instance);
            const QDir logs(QDir(instance->gameRoot()).filePath("logs"));
            QVERIFY(logs.mkpath("."));
            const auto name = scenario == "file" ? QStringLiteral("latest.log") : QStringLiteral("archived.log.gz");
            QByteArray bytes = content.toUtf8();
            if (scenario.startsWith("gzip")) {
                if (scenario == "gzip-limit")
                    bytes = QByteArray(16 * 1024 * 1024 + 1, 'x');
                QByteArray compressed;
                QVERIFY(GZip::zip(bytes, compressed));
                bytes = compressed;
            }
            QFile file(logs.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
            file.close();
            params.remove("content");
            params.insert("instance", id);
            params.insert("file", name);
        }
        deadline.start(15000);
        const auto execute = [&](const QJsonObject& values) { return api.execute("instance.log.upload", values, interaction); };
        if (scenario == "preflight") {
            for (const int invalid : { -1, 4, 256 }) {
                const PasteUpload::Type bad(invalid);
                QVERIFY(!bad.isValid());
                const auto pair = bad.make(content, custom);
                QVERIFY(!pair.first && !pair.second);
            }
            for (const auto& badBase : QStringList{ "file:///tmp/paste", "ftp://127.0.0.1/", "http:///no-host", "relative/path" }) {
                auto invalid = params;
                invalid.insert("baseUrl", badBase);
                const auto reply = execute(invalid);
                QVERIFY(!reply.value("ok").toBool());
                QCOMPARE(reply.value("exitCode").toInt(), 2);
            }
            params.insert("content", QStringLiteral(""));
            QCOMPARE(execute(params).value("exitCode").toInt(), 2);
            // Under 16 Mi characters, over 16 MiB after UTF-8 encoding.
            params.insert("content", QString(6 * 1024 * 1024, QChar(0x96ea)));
            const auto large = execute(params);
            QCOMPARE(large.value("exitCode").toInt(), 2);
            QVERIFY(large.value("error").toString().contains("16 MiB"));
        } else {
            const auto reply = execute(params);
            QCOMPARE(reply.value("ok").toBool(), !failure && !preflight);
            if (failure || preflight) {
                const auto error = reply.value("error").toString();
                QVERIFY(!error.isEmpty() && !reply.contains("data"));
                if (scenario == "service-error") {
                    QVERIFY(error.contains("N05Rejected"));
                    if (service == 2)
                        QVERIFY(error.contains("N05Code"));
                }
                if (scenario == "http-202")
                    QVERIFY(error.contains("202"));
                if (scenario == "gzip-limit") {
                    QCOMPARE(reply.value("exitCode").toInt(), 2);
                    QVERIFY(error.contains("16 MiB"));
                }
            } else {
                const auto data = reply.value("data").toObject();
                QCOMPARE(data.value("url").toString(), links.at(service));
                QCOMPARE(data.value("pasteType").toInt(-1), service);
                QVERIFY(data.value("truncated").isBool());
                QCOMPARE(data.value("truncated").toBool(), shortened);
            }
        }
        deadline.stop();
        QVERIFY(!timedOut && !api.currentTask());
        QVERIFY(routeOk);
        QCOMPARE(routed, !preflight);
        QCOMPARE(terminals, preflight ? 0 : 1);
        QCOMPARE(api.isCancellationRequested(), cancelled);
        QCOMPARE(cancellations, cancelled ? 1 : 0);
        QCOMPARE(aborted, cancellations);
    }
    QCOMPARE(blocked.count(), 0);
    QVERIFY(network->valid && framingOk);
    QCOMPARE(bodies.size(), preflight ? 0 : (scenario == "retry" ? 2 : 1));
    if (!gui)
        QCOMPARE(network->posts, bodies.size());
    for (int i = 0; i < bodies.size(); ++i) {
        const auto& body = bodies.at(i);
        const auto& mime = types.at(i);
        QVERIFY(requestLines.at(i).startsWith("POST " + path.toUtf8() + ' ')
                || (gui && requestLines.at(i).startsWith("POST " + localUrl.toEncoded() + ' ')));
        QString decoded;
        if (service == 0) {
            QVERIFY(mime.startsWith("multipart/form-data;") && mime.contains("boundary="));
            const auto boundary = mime.mid(mime.indexOf("boundary=") + 9).replace("\"", "");
            QVERIFY(!boundary.isEmpty());
            QCOMPARE(body.count("--" + boundary), 2);
            QVERIFY(body.startsWith("--" + boundary + "\r\n"));
            QVERIFY(body.contains("name=\"file\"; filename=\"log.txt\""));
            QVERIFY(body.toLower().contains("content-type: text/plain"));
            QVERIFY(body.endsWith("\r\n\r\n" + expected.toUtf8() + "\r\n--" + boundary + "--\r\n"));
            continue;
        } else if (service == 1) {
            QCOMPARE(mime, QByteArray("text/plain"));
            QCOMPARE(body, expected.toUtf8());
            continue;
        } else if (service == 2) {
            QCOMPARE(mime, QByteArray("application/json"));
            const auto paste = QJsonDocument::fromJson(body).object();
            const auto files = paste.value("files").toArray();
            QCOMPARE(files.size(), 1);
            const auto file = files.first().toObject();
            QCOMPARE(file.value("name").toString(), QStringLiteral("log.txt"));
            const auto text = file.value("content").toObject();
            QCOMPARE(text.value("format").toString(), QStringLiteral("text"));
            decoded = text.value("value").toString();
            const auto expires = QDateTime::fromString(paste.value("expires").toString(), Qt::ISODate);
            QVERIFY(expires.isValid() && expires.offsetFromUtc() == 0);
            QVERIFY(expires >= started.addDays(100).addSecs(-1) && expires <= QDateTime::currentDateTimeUtc().addDays(100));
        } else {
            QCOMPARE(mime, QByteArray("application/x-www-form-urlencoded"));
            QVERIFY(body.startsWith("content=") && !body.contains('&') && !body.contains('+'));
            if (!longLog)
                QVERIFY(body.startsWith("content=%2B%20%26%3D%252F%23%3F%20%E9%9B%AA%0D%0A"));
            decoded = QString::fromUtf8(QByteArray::fromPercentEncoding(body.mid(8)));
        }
        if (shortened) {
            QVERIFY(decoded.startsWith(head + '\n') && decoded.endsWith('\n' + tail));
            QVERIFY(!decoded.contains("OMIT-MIDDLE"));
            const auto middle = decoded.mid(head.size(), decoded.size() - head.size() - tail.size());
            QCOMPARE(middle.count("Log truncated"), 1);
            QVERIFY(middle.contains("Middle portion omitted"));
            QVERIFY(!middle.contains(QRegularExpression("[0-9]")));
            QVERIFY(decoded.count('\n') < 25000);
        } else {
            QCOMPARE(decoded, expected);
        }
    }
}
