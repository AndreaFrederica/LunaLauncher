// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::reauthenticationKeepsAccountUntilSuccess()
{
    AccountList accounts;
    auto first = MinecraftAccount::createOffline("First");
    auto other = MinecraftAccount::createOffline("Other");
    auto renewed = MinecraftAccount::createOffline("First");
    accounts.addAccount(first);
    accounts.addAccount(other);
    accounts.setDefaultAccount(first);
    QSignalSpy removed(&accounts, &AccountList::rowsRemoved);
    QSignalSpy changed(&accounts, &AccountList::defaultAccountChanged);
    QVERIFY(!accounts.replaceAuthenticatedAccount(first, nullptr));
    QVERIFY(!accounts.replaceAuthenticatedAccount(first, other));
    QVERIFY(accounts.defaultAccount() == first && accounts.at(0) == first);
    QCOMPARE(changed.count(), 0);
    QVERIFY(accounts.replaceAuthenticatedAccount(first, renewed));
    QVERIFY(accounts.at(0) == renewed && accounts.defaultAccount() == renewed);
    QVERIFY(!accounts.replaceAuthenticatedAccount(first, MinecraftAccount::createOffline("First")));
    QVERIFY(accounts.at(0) == renewed && accounts.at(1) == other);
    QCOMPARE(accounts.count(), 2);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(removed.count(), 0);
}

void ClassicWorkflowTest::invalidArchiveHasDiagnostic()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file(dir.filePath("java.zip"));
    MMCZip::ArchiveReader reader(file.fileName());
    const auto missing = reader.collectFiles();
    QVERIFY(!missing && !missing.error().isEmpty());
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not a zip"), 9);
    file.close();
    const auto malformed = reader.collectFiles();
    QVERIFY(!malformed && !malformed.error().isEmpty());
    QVERIFY(malformed.error() != missing.error());
    QVERIFY(reader.getFiles().isEmpty());
}

void ClassicWorkflowTest::emptyMinecraftVersionList()
{
    Meta::VersionList versions("net.minecraft");
    QVERIFY(!versions.getLatest(true));
    QVERIFY(!versions.getLatest(false));
}

void ClassicWorkflowTest::resizeLogBuffer()
{
    LogModel model;
    model.setMaxLines(5);
    for (int i = 0; i < 4; ++i)
        model.append(MessageLevel::Info, QString::number(i));
    QPersistentModelIndex newest(model.index(3, 0));
    model.setMaxLines(3);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.toPlainText(), QStringLiteral("1\n2\n3\n"));
    model.append(MessageLevel::Warning, "4");
    QCOMPARE(model.previousLevel().value(), MessageLevel::Warning);
    model.setMaxLines(2);
    QCOMPARE(newest.row(), 0);
    QCOMPARE(newest.data().toString(), QStringLiteral("3"));
    QCOMPARE(model.toPlainText(), QStringLiteral("3\n4\n"));
    model.append(MessageLevel::Info, "5");
    model.setMaxLines(5);
    QCOMPARE(model.toPlainText(), QStringLiteral("4\n5\n"));
    model.setMaxLines(0);
    model.append(MessageLevel::Info, "6");
    QCOMPARE(model.toPlainText(), QStringLiteral("6\n"));
}

void ClassicWorkflowTest::historyReloadAfterOpenFailure()
{
    QDir logs(APPLICATION->dataRoot() + "/logs");
    QVERIFY(logs.mkpath("."));
    QFile file(logs.filePath("test-history.log.gz"));
    QByteArray compressed;
    QByteArray payload(16383, 'x');
    payload += QStringLiteral("中\r\n\r\n末行").toUtf8();
    QVERIFY(GZip::zip(payload, compressed));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(compressed), compressed.size());
    file.close();
    OtherLogsPage page("history", "History", "");
    page.openedImpl();
    auto* list = page.findChild<QComboBox*>("selectLogBox");
    auto* view = page.findChild<LogView*>("text");
    auto* reload = page.findChild<QPushButton*>("btnReload");
    QVERIFY(list && view && reload);
    const auto index = list->findText("test-history.log.gz", Qt::MatchEndsWith);
    QVERIFY(index > 0);
    list->setCurrentIndex(index);
    QVERIFY(view->toPlainText().contains(QStringLiteral("中\n末行")));
#ifdef Q_OS_WIN
    auto* locked = _wfsopen(file.fileName().toStdWString().c_str(), L"rb", _SH_DENYRW);
    QVERIFY(locked);
    bool sawError = false;
    QTimer::singleShot(0, &page, [&] {
        if (auto* box = page.findChild<QMessageBox*>()) {
            sawError = box->text().contains("test-history.log.gz");
            box->accept();
        }
    });
    reload->click();
    fclose(locked);
    QVERIFY(sawError);
    QVERIFY(reload->isEnabled() && !view->isEnabled());
    QVERIFY(view->toPlainText().isEmpty());
#endif
    reload->click();
    QVERIFY(view->isEnabled());
    QVERIFY(view->toPlainText().contains(QStringLiteral("中\n末行")));
    auto* settings = APPLICATION->settings();
    const auto oldLimit = settings->get("ConsoleMaxLines");
    const auto oldStop = settings->get("ConsoleOverflowStop");
    settings->set("ConsoleMaxLines", 2);
    settings->set("ConsoleOverflowStop", true);
    reload->click();
    settings->set("ConsoleMaxLines", oldLimit);
    settings->set("ConsoleOverflowStop", oldStop);
    QVERIFY(view->toPlainText().contains(QStringLiteral("中")));
    QVERIFY(!view->toPlainText().contains(QStringLiteral("末行")));
    QVERIFY(view->toPlainText().contains("2"));
    list->setCurrentIndex(0);
    QVERIFY(!view->toPlainText().contains(QStringLiteral("中\n末行")));
    page.closedImpl();
}

void ClassicWorkflowTest::sameNameDownloads()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    ResourceFolderModel model(QDir(directory.path()), nullptr, false, false);
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QStringList hits;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::readyRead, socket, [socket, &hits] {
                if (!socket->canReadLine()) return;
                const auto path = socket->readLine().split(' ').value(1);
                hits << QString::fromLatin1(path);
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + QByteArray::number(path.size()) + "\r\n\r\n" + path);
                socket->disconnectFromHost();
            });
        }
    });
    QList<Resource*> candidates;
    ResourceUpdateDialog dialog(nullptr, nullptr, &model, candidates, true);
    for (int i = 0; i < 4; ++i) {
        auto pack = std::make_shared<ModPlatform::IndexedPack>();
        pack->provider = ModPlatform::ResourceProvider::MODRINTH;
        pack->name = i < 2 ? "Same name" : "Same dependency";
        ModPlatform::IndexedVersion version;
        version.fileName = QString::number(i) + ".jar";
        version.downloadUrl = QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(version.fileName);
        auto task = makeShared<ResourceDownloadTask>(pack, version, &model, false);
        dialog.appendResource({pack->name, {}, "old", version.fileName, std::nullopt, {}, pack->provider, task, i % 2 == 0},
                              i < 2 ? QStringList{} : QStringList{"parent"});
    }
    auto* tree = dialog.findChild<QTreeWidget*>("modTreeWidget");
    QVERIFY(tree);
    QCOMPARE(tree->topLevelItemCount(), 4);
    tree->sortItems(0, Qt::DescendingOrder);
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto* item = tree->topLevelItem(i);
        item->setCheckState(0, item->checkState(0) == Qt::Checked ? Qt::Unchecked : Qt::Checked);
    }
    const auto chosen = dialog.getTasks();
    QCOMPARE(chosen.size(), 2);
    for (const auto& task : chosen) {
        task->start();
        QTRY_VERIFY_WITH_TIMEOUT(task->isFinished(), 10000);
        QVERIFY2(task->wasSuccessful(), qPrintable(task->failReason()));
    }
    hits.sort();
    QCOMPARE(hits, (QStringList{"/1.jar", "/3.jar"}));
    for (int i = 0; i < 4; ++i) {
        QFile file(directory.filePath(QString::number(i) + ".jar"));
        QCOMPARE(file.exists(), i % 2 != 0);
        if (file.exists()) {
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), "/" + QByteArray::number(i) + ".jar");
        }
    }
}
