// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::flameChannelLoaderPriority()
{
    using namespace ModPlatform;
    FlameAPI api;
    auto file = [](int id, QString date, ModLoaderTypes loaders, IndexedVersionType channel) {
        IndexedVersion version;
        version.fileId = id;
        version.date = date;
        version.loaders = loaders;
        version.version_type = channel;
        return version;
    };
    const auto forge = file(1, "2026-01-02T00:00:00Z", Forge, IndexedVersionType::Release);
    const auto fabric = file(2, "2026-01-02T01:00:00+02:00", Fabric, IndexedVersionType::Release);
    const auto generic = file(3, "2026-01-01T23:30:00Z", {}, IndexedVersionType::Release);
    const auto beta = file(4, "2026-01-03T00:00:00Z", Fabric | Forge, IndexedVersionType::Beta);
    const auto bad = file(5, "not-a-date", Fabric, IndexedVersionType::Release);
    const QStringList release{ "release" };
    const QList<IndexedVersion> all{ bad, beta, fabric, forge };
    auto selected = api.getLatestVersion(all, {}, {}, false, release);
    QVERIFY(selected);
    QCOMPARE(selected->fileId.toInt(), 1);
    selected = api.getLatestVersion(all, { Fabric, Forge }, Forge, true, release);
    QVERIFY(selected);
    QCOMPARE(selected->fileId.toInt(), 2);
    selected = api.getLatestVersion(all, { Fabric }, Forge, true, release, QDateTime::fromString(generic.date, Qt::ISODate));
    QVERIFY(selected);
    QCOMPARE(selected->fileId.toInt(), 1);
    selected = api.getLatestVersion({ fabric, generic }, { Fabric }, {}, true, release);
    QVERIFY(selected);
    QCOMPARE(selected->fileId.toInt(), 3);
    selected = api.getLatestVersion(all, { Forge }, {}, true, {});
    QVERIFY(selected);
    QCOMPARE(selected->fileId.toInt(), 4);
    QVERIFY(!api.getLatestVersion(all, { Quilt }, {}, true, release));
    QVERIFY(!api.getLatestVersion(all, {}, {}, false, { "alpha" }));
    QVERIFY(!api.getLatestVersion({ bad }, {}, {}, false, {}));
}

void ClassicWorkflowTest::flameChannelUpdates_data()
{
    QTest::addColumn<QString>("scenario");
    for (const auto* name : { "old-release", "equal", "missing-current", "invalid-current", "invalid-target", "new-release",
                              "restricted-old", "restricted-new", "no-loader", "wrong-loader", "other-project", "all-once", "metadata-only" })
        QTest::newRow(name) << QString::fromLatin1(name);
}

void ClassicWorkflowTest::flameChannelUpdates()
{
    QFETCH(QString, scenario);
    const bool missing = scenario == "missing-current" || scenario == "metadata-only";
    const bool unknown = scenario == "missing-current" || scenario == "invalid-current";
    const bool restricted = scenario.startsWith("restricted-");
    const bool noLoader = scenario == "no-loader";
    const bool allOnce = scenario == "all-once";
    const bool restoreFile = scenario == "metadata-only";
    const bool newer = scenario == "new-release" || scenario == "restricted-new" || noLoader || allOnce || restoreFile;
    const int target = allOnce ? 103 : 102;
    QTemporaryDir store;
    QVERIFY(store.isValid());
    const QString id = "P05-" + scenario;
    QVERIFY(QDir(store.path()).mkdir(id));
    QDir root(store.filePath(id));
    QFile cfg(root.filePath("instance.cfg"));
    QVERIFY(cfg.open(QIODevice::WriteOnly));
    QVERIFY(cfg.write("[General]\nInstanceType=OneSix\nname=P05\n") > 0);
    cfg.close();
    QFile pack(root.filePath("mmc-pack.json"));
    QVERIFY(pack.open(QIODevice::WriteOnly));
    QVERIFY(pack.write(R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21.1"}]})") > 0);
    pack.close();

    int lists = 0, projects = 0, logs = 0, unexpected = 0;
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    const QByteArray localBytes("local fixture");
    const auto localHash = QString::fromLatin1(QCryptographicHash::hash(localBytes, QCryptographicHash::Sha1).toHex());
    const auto file = [&](int number, int channel, QString date, QString loader, bool blocked) {
        QJsonArray games{ "1.21.1" };
        if (!loader.isEmpty()) games.append(loader);
        const QString name = QString::number(number);
        const auto hash = number == 101 ? localHash : QString(40, number == 102 ? 'b' : 'c');
        return QJsonObject{ { "id", number }, { "modId", scenario == "other-project" && number == 102 ? 502 : 501 }, { "displayName", name }, { "fileName", name + ".jar" },
                            { "fileDate", date }, { "releaseType", channel }, { "gameVersions", games },
                            { "hashes", QJsonArray{ QJsonObject{ { "algo", 1 }, { "value", hash } } } },
                            { "downloadUrl", blocked ? QString() : base + "/" + name + ".jar" } };
    };
    const QString loader = noLoader ? QString() : QStringLiteral("Fabric");
    QString date = "2026-01-01T23:30:00.001Z";
    if (scenario == "old-release" || scenario == "restricted-old") date = "2026-01-02T01:00:00+02:00";
    if (scenario == "equal") date = "2026-01-02T00:30:00+01:00";
    if (scenario == "invalid-target") date = "not-a-date";
    QJsonArray files{ file(102, 1, date, scenario == "wrong-loader" ? QStringLiteral("Forge") : loader, restricted),
                      file(103, 3, "2026-02-01T00:00:00Z", loader, false) };
    if (!missing)
        files.append(file(101, 2, scenario == "invalid-current" ? "invalid" : "2026-01-01T23:30:00Z", loader, false));
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}]() mutable {
                input += socket->readAll();
                if (!input.contains("\r\n\r\n")) return;
                const auto path = QUrl::fromEncoded(input.split(' ').value(1)).path();
                QJsonObject reply;
                if (path == "/mods/501/files") {
                    ++lists;
                    reply.insert("data", files);
                } else if (path == "/mods/501") {
                    ++projects;
                    reply.insert("data", QJsonObject{ { "id", 501 }, { "name", "Example" }, { "slug", "example" },
                                                     { "links", QJsonObject{ { "websiteUrl", base + "/example" } } } });
                } else if (path == QStringLiteral("/mods/501/files/%1/changelog").arg(target)) {
                    ++logs;
                    reply.insert("data", "local changelog");
                } else {
                    ++unexpected;
                }
                const auto body = QJsonDocument(reply).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });

    auto* settings = APPLICATION->settings();
    auto* instances = APPLICATION->instances();
    const auto stores = instances->instanceDirectories();
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto mirror = settings->get("CurseForgeMirror");
    const auto url = settings->get("CurseForgeMirrorURL");
    const auto channels = settings->get("ModUpdateReleaseTypes");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto restore = qScopeGuard([&] {
        instances->setPrismStores(stores);
        settings->set("CurseForgeMirror", mirror);
        settings->set("CurseForgeMirrorURL", url);
        settings->set("ModUpdateReleaseTypes", channels);
        settings->set("NetworkRetryLimit", retries);
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    settings->set("NetworkRetryLimit", 0);
    settings->set("CurseForgeMirror", int(ModApiMirror::Custom));
    settings->set("CurseForgeMirrorURL", base);
    QCOMPARE(ModApiMirror::curseForgeBaseUrl(), base);
    const QString defaults = R"(["ReLeAsE"])";
    settings->set("ModUpdateReleaseTypes", defaults);
    instances->setPrismStores({ store.path() });
    auto* instance = dynamic_cast<MinecraftInstance*>(instances->getInstanceById(id));
    QVERIFY(instance);
    const auto model = instance->loaderModList();
    QVERIFY(model);
    QVERIFY(model->dir().mkpath("."));
    Metadata::ModStruct meta;
    meta.name = "Example";
    meta.slug = "example";
    meta.filename = "example.jar";
    meta.provider = ModPlatform::ResourceProvider::FLAME;
    meta.file_id = 101;
    meta.project_id = 501;
    meta.hash_format = "sha1";
    meta.hash = localHash;
    meta.mode = "metadata:curseforge";
    if (!noLoader) meta.loaders = ModPlatform::Fabric;
    QFile jar(model->dir().filePath(meta.filename));
    if (!restoreFile) {
        QVERIFY(jar.open(QIODevice::WriteOnly));
        QCOMPARE(jar.write(localBytes), localBytes.size());
        jar.close();
    }
    QVERIFY(Metadata::update(model->indexDir(), meta));
    Resource resource;
    resource.setMetadata(meta);
    resource.setStatus(restoreFile ? ResourceStatus::NOT_INSTALLED : ResourceStatus::INSTALLED);
    QList<Resource*> resources{ &resource };
    std::vector<Version> versions{ Version("1.21.1") };
    QList<ModPlatform::ModLoaderType> loaders;
    if (!noLoader) loaders.append(ModPlatform::Fabric);
    auto releaseTypes = ModPlatform::IndexedVersionType::normalizeReleaseTypes(Json::toStringList(settings->get("ModUpdateReleaseTypes").toString()));
    QCOMPARE(releaseTypes, QStringList{ "release" });
    if (allOnce) releaseTypes.clear();
    FlameCheckUpdate check(resources, versions, loaders, model.get(), releaseTypes);
    QSignalSpy finished(&check, &Task::finished);
    QSignalSpy failures(&check, &CheckUpdateTask::checkFailed);
    check.start();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
    QVERIFY2(check.wasSuccessful(), qPrintable(check.failReason()));
    const auto updates = check.getUpdates();
    const auto deps = check.getDependencies();
    QCOMPARE(lists, 1);
    QCOMPARE(projects, int(newer && restricted));
    QCOMPARE(logs, int(newer && !restricted));
    QCOMPARE(failures.size(), int(unknown || (newer && restricted)));
    if (!failures.isEmpty())
        QCOMPARE(failures.first().at(2).toUrl(), restricted ? QUrl(base + "/example/download/102") : QUrl());
    QCOMPARE(int(updates.size()), int(newer && !restricted));
    if (!updates.empty()) QCOMPARE(updates.front().download->getVersionID().toInt(), target);
    if (unknown || (newer && restricted)) {
        QVERIFY(deps.isEmpty());
    } else {
        QCOMPARE(deps.size(), 1);
        QCOMPARE(deps.first()->version.fileId.toInt(), newer ? target : 101);
    }

    struct Interaction final : UserInteraction {
        void status(const QString&) override {}
        void deviceCode(const QString&, const QString&, int) override {}
        std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
        std::optional<int> select(const QString&, const QJsonArray&) override { return std::nullopt; }
    } interaction;
    LauncherApi api;
    QJsonObject params{ { "instance", id }, { "kind", "mods" }, { "minecraftVersion", "1.21.1" },
                        { "loaders", noLoader ? QJsonArray{} : QJsonArray{ "fabric" } } };
    if (allOnce) params.insert("releaseTypes", QJsonArray{});
    const auto result = api.execute("resource.updates.check", params, interaction);
    QVERIFY2(result.value("ok").toBool(), QJsonDocument(result).toJson().constData());
    const auto data = result.value("data").toObject();
    const auto planned = data.value("updates").toArray();
    QCOMPARE(lists, restoreFile ? 1 : 2);
    QCOMPARE(planned.size(), int(newer && !restoreFile));
    if (!planned.isEmpty()) {
        const auto version = planned.at(0).toObject().value("target").toObject();
        QCOMPARE(version.value("versionId").toString(), QString::number(target));
        QCOMPARE(version.value("requiresManualDownload").toBool(), restricted);
    } else {
        const auto skipped = data.value("skipped").toArray();
        QCOMPARE(skipped.size(), 1);
        const QString reason = restoreFile ? "missing-or-unreadable-file" : unknown ? "current-version-not-in-results" : "up-to-date";
        QCOMPARE(skipped.at(0).toObject().value("reason").toString(), reason);
    }
    if (allOnce) {
        params.remove("releaseTypes");
        const auto again = api.execute("resource.updates.check", params, interaction);
        QVERIFY(again.value("ok").toBool());
        const auto next = again.value("data").toObject().value("updates").toArray();
        QCOMPARE(next.size(), 1);
        QCOMPARE(next.at(0).toObject().value("target").toObject().value("versionId").toString(), QStringLiteral("102"));
    }
    QCOMPARE(settings->get("ModUpdateReleaseTypes").toString(), defaults);
    QCOMPARE(projects, int(newer && restricted));
    QCOMPARE(logs, int(newer && !restricted));
    QCOMPARE(unexpected, 0);
}

void ClassicWorkflowTest::flamePostPayloadsUseIntegerIds()
{
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());

    int filesHits = 0, modsHits = 0, fingerprintsHits = 0, badTypeHits = 0;
    QList<qint64> seenFingerprints;

    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}]() mutable {
                input += socket->readAll();
                const int headerEnd = input.indexOf("\r\n\r\n");
                if (headerEnd < 0)
                    return;
                const QByteArray headerBlock = input.left(headerEnd);
                int contentLength = 0;
                for (const auto& line : headerBlock.split('\n')) {
                    if (line.toLower().startsWith("content-length:"))
                        contentLength = line.mid(line.indexOf(':') + 1).trimmed().toInt();
                }
                const QByteArray bodyBytes = input.mid(headerEnd + 4);
                if (bodyBytes.size() < contentLength)
                    return;

                const auto path = QUrl::fromEncoded(headerBlock.split(' ').value(1)).path();
                const auto reqDoc = QJsonDocument::fromJson(bodyBytes.left(contentLength));
                const auto reqObj = reqDoc.object();

                auto checkIntArray = [&](const QString& key, QList<qint64>* out = nullptr) {
                    if (!reqObj.contains(key) || !reqObj.value(key).isArray())
                        return false;
                    const auto arr = reqObj.value(key).toArray();
                    if (arr.isEmpty())
                        return false;
                    for (const auto& val : arr) {
                        if (!val.isDouble())
                            return false;
                        if (out)
                            out->append(static_cast<qint64>(val.toDouble()));
                    }
                    return true;
                };

                QByteArray statusLine = "HTTP/1.1 200 OK";
                QJsonObject reply;
                if (path == "/mods/files") {
                    ++filesHits;
                    if (!checkIntArray("fileIds")) {
                        ++badTypeHits;
                        statusLine = "HTTP/1.1 400 Bad Request";
                        reply.insert("error", "expected integer fileIds");
                    } else {
                        reply.insert("data", QJsonArray{ QJsonObject{
                            { "id", 6195999 },
                            { "modId", 840873 },
                            { "displayName", "test-mod.jar" },
                            { "fileName", "test-mod.jar" },
                            { "fileDate", "2026-01-01T00:00:00Z" },
                            { "releaseType", 1 },
                            { "gameVersions", QJsonArray{ "1.20.1", "Forge" } },
                            { "hashes", QJsonArray{} },
                            { "downloadUrl", base + "/test-mod.jar" },
                        } });
                    }
                } else if (path == "/mods") {
                    ++modsHits;
                    if (!checkIntArray("modIds")) {
                        ++badTypeHits;
                        statusLine = "HTTP/1.1 400 Bad Request";
                        reply.insert("error", "expected integer modIds");
                    } else {
                        reply.insert("data", QJsonArray{ QJsonObject{
                            { "id", 840873 },
                            { "classId", 6 },
                            { "name", "Test Mod" },
                            { "slug", "test-mod" },
                            { "links", QJsonObject{ { "websiteUrl", base + "/test-mod" } } },
                        } });
                    }
                } else if (path == "/fingerprints") {
                    ++fingerprintsHits;
                    if (!checkIntArray("fingerprints", &seenFingerprints)) {
                        ++badTypeHits;
                        statusLine = "HTTP/1.1 400 Bad Request";
                        reply.insert("error", "expected integer fingerprints");
                    } else {
                        reply.insert("data", QJsonObject{ { "exactMatches", QJsonArray{} } });
                    }
                } else {
                    statusLine = "HTTP/1.1 404 Not Found";
                }

                const auto body = QJsonDocument(reply).toJson(QJsonDocument::Compact);
                socket->write(statusLine + "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        }
    });

    auto* settings = APPLICATION->settings();
    const auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    const auto mirror = settings->get("CurseForgeMirror");
    const auto mirrorUrl = settings->get("CurseForgeMirrorURL");
    const auto retries = settings->get("NetworkRetryLimit");
    const auto fallback = settings->get("CurseForgeModrinthFallback");
    const auto mrBlocked = settings->get("FallbackMRBlockedMods");
    const auto restore = qScopeGuard([&] {
        settings->set("CurseForgeMirror", mirror);
        settings->set("CurseForgeMirrorURL", mirrorUrl);
        settings->set("NetworkRetryLimit", retries);
        settings->set("CurseForgeModrinthFallback", fallback);
        settings->set("FallbackMRBlockedMods", mrBlocked);
        network->setProxy(proxy);
    });

    network->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    settings->set("NetworkRetryLimit", 0);
    settings->set("CurseForgeModrinthFallback", false);
    settings->set("FallbackMRBlockedMods", false);
    settings->set("CurseForgeMirror", int(ModApiMirror::Custom));
    settings->set("CurseForgeMirrorURL", base);

    Flame::Manifest manifest;
    Flame::File entry;
    entry.projectId = 840873;
    entry.fileId = 6195999;
    manifest.files.insert(entry.fileId, entry);

    Flame::FileResolvingTask resolver(manifest);
    QSignalSpy resolvedSpy(&resolver, &Task::finished);
    resolver.start();
    QTRY_COMPARE_WITH_TIMEOUT(resolvedSpy.size(), 1, 10000);
    QVERIFY2(resolver.wasSuccessful(), qPrintable(resolver.failReason()));

    FlameAPI flameApi;
    auto [fpTask, fpResponse] = flameApi.matchFingerprints({ 123456789U, 3000000000U });
    Q_UNUSED(fpResponse);
    QSignalSpy fpSpy(fpTask.get(), &Task::finished);
    fpTask->start();
    QTRY_COMPARE_WITH_TIMEOUT(fpSpy.size(), 1, 10000);
    QVERIFY2(fpTask->wasSuccessful(), qPrintable(fpTask->failReason()));

    QCOMPARE(badTypeHits, 0);
    QCOMPARE(filesHits, 1);
    QCOMPARE(modsHits, 1);
    QCOMPARE(fingerprintsHits, 1);
    QCOMPARE(seenFingerprints, (QList<qint64>{ 123456789LL, 3000000000LL }));

    // Verify POST ApiRequest configures official fallback for MCIM mirror.
    settings->set("CurseForgeMirror", int(ModApiMirror::MCIM));
    const QUrl mcimFilesUrl(QStringLiteral("https://mod.mcimirror.top/curseforge/v1/mods/files"));
    const QUrl officialFilesUrl(BuildConfig.FLAME_BASE_URL + QStringLiteral("/mods/files"));
    auto [postReq, postBuf] = Net::ApiRequest::makeByteArray(mcimFilesUrl, QByteArrayLiteral("{\"fileIds\":[6195999]}"));
    Q_UNUSED(postBuf);
    QCOMPARE(postReq->url(), mcimFilesUrl);
    QCOMPARE(postReq->fallbackUrl(), officialFilesUrl);
}

void ClassicWorkflowTest::reviewMessageBoxFilterAndSelection()
{
    std::unique_ptr<ReviewMessageBox> box(ReviewMessageBox::create(nullptr, "Confirm updates", ""));
    box->appendResource({ "Create", "create-1.0.jar", "Modrinth", {}, "release", true });
    box->appendResource({ "Sodium", "sodium-0.5.jar", "Modrinth", {}, "release", true });
    box->appendResource({ "Lithium", "lithium-0.12.jar", "CurseForge", {}, "release", true });

    auto* tree = box->findChild<QTreeWidget*>("modTreeWidget");
    auto* search = box->findChild<QLineEdit*>("searchEdit");
    auto* selectAll = box->findChild<QPushButton*>("selectAllButton");
    auto* deselectAll = box->findChild<QPushButton*>("deselectAllButton");
    QVERIFY(tree && search && selectAll && deselectAll);
    QCOMPARE(tree->topLevelItemCount(), 3);

    // Deselect all visible items.
    deselectAll->click();
    QCOMPARE(box->deselectedResources().size(), 3);

    // Filter to "sod" and select only matching visible items.
    search->setText("sod");
    QVERIFY(tree->topLevelItem(0)->isHidden());
    QVERIFY(!tree->topLevelItem(1)->isHidden());
    QVERIFY(tree->topLevelItem(2)->isHidden());
    selectAll->click();
    QCOMPARE(box->deselectedResources(), (QStringList{ "Create", "Lithium" }));

    // Clear filter and select all.
    search->clear();
    QVERIFY(!tree->topLevelItem(0)->isHidden());
    QVERIFY(!tree->topLevelItem(1)->isHidden());
    QVERIFY(!tree->topLevelItem(2)->isHidden());
    selectAll->click();
    QVERIFY(box->deselectedResources().isEmpty());
}

void ClassicWorkflowTest::modCategoryStorePersistence()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir modsDir(dir.path());

    ModCategoryStore store;
    store.setCategory({ "sodium-0.5.jar", "lithium-0.12.jar.disabled" }, "Performance");
    store.setCategory({ "create-1.20.jar" }, "Tech");
    QVERIFY(store.save(modsDir));

    ModCategoryStore reloaded;
    QVERIFY(reloaded.load(modsDir));
    QCOMPARE(reloaded.categories(), (QStringList{ "Performance", "Tech" }));
    QCOMPARE(reloaded.categoryFor("sodium-0.5.jar.disabled"), QString("Performance"));
    QCOMPARE(reloaded.categoryFor("lithium-0.12.jar"), QString("Performance"));
    QCOMPARE(reloaded.categoryFor("create-1.20.jar"), QString("Tech"));

    QVERIFY(reloaded.renameCategory("Performance", "Optimization"));
    QCOMPARE(reloaded.categoryFor("sodium-0.5.jar"), QString("Optimization"));
    QVERIFY(reloaded.removeCategory("Tech"));
    QCOMPARE(reloaded.categoryFor("create-1.20.jar"), QString());
    QCOMPARE(reloaded.categories(), (QStringList{ "Optimization" }));
}

void ClassicWorkflowTest::modAutoCategorizeMapping()
{
    QCOMPARE(ModAutoCategorize::mapRawCategory({ "fabric", "forge", "library", "utility" }, true), QStringLiteral("前置库"));
    QCOMPARE(ModAutoCategorize::mapRawCategory({ "fabric", "library", "utility" }, false), QStringLiteral("Library"));
    QCOMPARE(ModAutoCategorize::mapRawCategory({ "neoforge", "optimization", "utility" }, true), QStringLiteral("性能优化"));
    QCOMPARE(ModAutoCategorize::mapRawCategory({ "technology", "decoration" }, false), QStringLiteral("Technology"));
    QCOMPARE(ModAutoCategorize::mapRawCategory({ "magic" }, true), QStringLiteral("魔法"));
    QCOMPARE(ModAutoCategorize::mapRawCategory({ "fabric", "forge" }, true), QString());
}
