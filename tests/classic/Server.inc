// SPDX-License-Identifier: GPL-3.0-only
namespace {
static bool svWrite(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

static QByteArray svRead(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// Only service modal dialogs belonging to this test's page tree. The timer dies with the fixture.
struct ServerDialogs {
    QTimer timer;
    QString input;
    int prompts = 0;
    int warnings = 0;
    int errors = 0;
    int other = 0;
    QString lastMessage;

    explicit ServerDialogs(QWidget* root)
    {
        QObject::connect(&timer, &QTimer::timeout, &timer, [this, root] {
            auto* modal = QApplication::activeModalWidget();
            if (!modal || !root->findChildren<QDialog*>().contains(qobject_cast<QDialog*>(modal)))
                return;
            if (auto* prompt = qobject_cast<QInputDialog*>(modal)) {
                ++prompts;
                if (input.isNull()) {
                    prompt->reject();
                } else {
                    prompt->setTextValue(input);
                    prompt->accept();
                }
            } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
                lastMessage = box->text();
                if (box->icon() == QMessageBox::Warning)
                    ++warnings;
                else if (box->icon() == QMessageBox::Critical)
                    ++errors;
                else
                    ++other;
                box->accept();
            }
        });
        timer.start(5);
    }
};

}  // namespace

void ClassicWorkflowTest::serverUnopenedPagesDoNotWrite()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    const QStringList names{ "ops.json", "whitelist.json", "banned-players.json", "banned-ips.json", "server.properties",
                             "bukkit.yml", "spigot.yml" };
    GenericPageProvider provider("SV01");
    provider.addPageCreator([&] { return new ServerSettingsPage(&instance); });
    provider.addPageCreator([&] { return new ServerOpsPage(&instance); });
    for (auto type : { ServerPlayerListPage::Whitelist, ServerPlayerListPage::BannedPlayers, ServerPlayerListPage::BannedIPs })
        provider.addPageCreator([&, type] { return new ServerPlayerListPage(&instance, type); });
    provider.addPageCreator([&] { return new ServerPropertyPage(&instance); });
    for (auto type : { ServerYamlEditorPage::Bukkit, ServerYamlEditorPage::Spigot })
        provider.addPageCreator([&, type] { return new ServerYamlEditorPage(&instance, type); });
    for (bool exists : { false, true }) {
        if (exists) {
            for (const auto& name : names)
                QVERIFY(svWrite(root.filePath(name), name.toUtf8() + "\r\n# untouched\r\n"));
        }
        PageContainer pages(&provider, "server-settings");
        ServerDialogs dialogs(&pages);
        QVERIFY(pages.selectedPage() && pages.selectedPage()->id() == "server-settings");
        QCOMPARE(pages.getPages().size(), names.size() + 1);
        QVERIFY(pages.saveAll());
        QVERIFY(pages.prepareToClose());
        QCOMPARE(dialogs.errors + dialogs.warnings + dialogs.other + dialogs.prompts, 0);
        for (const auto& name : names) {
            QCOMPARE(QFileInfo::exists(root.filePath(name)), exists);
            if (exists)
                QCOMPARE(svRead(root.filePath(name)), name.toUtf8() + "\r\n# untouched\r\n");
        }
    }
}

void ClassicWorkflowTest::serverListEdits_data()
{
    QTest::addColumn<QString>("filename");
    QTest::addColumn<int>("kind");
    QTest::newRow("ops") << QStringLiteral("ops.json") << -1;
    QTest::newRow("whitelist") << QStringLiteral("whitelist.json") << int(ServerPlayerListPage::Whitelist);
    QTest::newRow("players") << QStringLiteral("banned-players.json") << int(ServerPlayerListPage::BannedPlayers);
    QTest::newRow("ips") << QStringLiteral("banned-ips.json") << int(ServerPlayerListPage::BannedIPs);
}

void ClassicWorkflowTest::serverListEdits()
{
    QFETCH(QString, filename);
    QFETCH(int, kind);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto path = root.filePath(filename);
    ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    const bool ip = kind == ServerPlayerListPage::BannedIPs;
    const QString key = ip ? "ip" : "name";
    const QString same = ip ? "192.0.2.1" : "Alex";
    const QString added = ip ? "192.0.2.2" : "Robin";
    GenericPageProvider provider("SV01");
    provider.addPageCreator([&] { return new ServerSettingsPage(&instance); });
    provider.addPageCreator([&]() -> BasePage* {
        if (kind < 0)
            return new ServerOpsPage(&instance);
        return new ServerPlayerListPage(&instance, static_cast<ServerPlayerListPage::ListType>(kind));
    });
    PageContainer pages(&provider, "server-settings");
    ServerDialogs dialogs(&pages);
    auto* page = pages.getPages().last();
    auto* widget = dynamic_cast<QWidget*>(page);
    QVERIFY(widget);
    auto* list = widget->findChild<QListWidget*>();
    QVERIFY(list);
    const auto buttons = widget->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly);
    QCOMPARE(buttons.size(), 2);
    auto* add = buttons.first();
    auto* remove = buttons.last();
    const auto reopen = [&] {
        return pages.selectPage("server-settings") && pages.selectedPage() != page && pages.selectPage(page->id()) &&
               pages.selectedPage() == page;
    };
    for (const auto& bad : { QByteArray("["), QByteArray("{}"), QByteArray("[{\"name\":\"OK\",\"ip\":\"192.0.2.1\"},{}]") }) {
        QVERIFY(svWrite(path, bad));
        const int before = dialogs.warnings;
        QVERIFY(reopen());
        QCOMPARE(dialogs.warnings, before + 1);
        QVERIFY(dialogs.lastMessage.contains(filename));
        QCOMPARE(list->count(), 0);
        QVERIFY(!add->isEnabled() && !remove->isEnabled());
        QVERIFY(pages.saveAll());
        QCOMPARE(svRead(path), bad);
    }
    QVERIFY(QFile::remove(path));
    QVERIFY(reopen());
    QVERIFY(add->isEnabled() && remove->isEnabled());
    add->click();  // cancel
    QCOMPARE(dialogs.prompts, 1);
    QCOMPARE(list->count(), 0);
    QVERIFY(pages.saveAll());
    QVERIFY(!QFileInfo::exists(path));
    dialogs.input = added;
    add->click();
    QCOMPARE(list->count(), 1);
    QVERIFY(svWrite(path, "[]"));  // file appeared after the missing-file snapshot
    QVERIFY(!pages.prepareToClose());
    QCOMPARE(dialogs.errors, 1);
    QVERIFY(dialogs.lastMessage.contains(filename));
    QCOMPARE(svRead(path), QByteArray("[]"));
    QVERIFY(QFile::remove(path));
    QVERIFY(pages.saveAll());
    const auto created = QJsonDocument::fromJson(svRead(path)).array();
    QCOMPARE(created.size(), 1);
    const auto entry = created.first().toObject();
    QCOMPARE(entry.value(key).toString(), added);
    if (!ip)
        QCOMPARE(entry.value("uuid").toString(), QStringLiteral("00000000-0000-0000-0000-000000000000"));
    if (kind < 0) {
        QCOMPARE(entry.value("level").toInt(), 4);
        QVERIFY(entry.value("bypassesPlayerLimit").isBool() && !entry.value("bypassesPlayerLimit").toBool());
    } else if (kind != ServerPlayerListPage::Whitelist) {
        QCOMPARE(entry.value("source").toString(), QStringLiteral("Luna Launcher"));
        QCOMPARE(entry.value("expires").toString(), QStringLiteral("forever"));
        QCOMPARE(entry.value("reason").toString(), QStringLiteral("Banned by an operator"));
        QVERIFY(QDateTime::fromString(entry.value("created").toString(), Qt::ISODate).isValid());
    }
    QJsonObject keep{ { key, same }, { "level", 2 }, { "bypassesPlayerLimit", true }, { "reason", "keep" },
                      { "source", "admin" }, { "expires", "2030-01-01" }, { "custom", QJsonObject{ { "n", 7 } } } };
    if (!ip)
        keep.insert("uuid", "00000000-0000-4000-8000-000000000002");
    auto drop = keep;
    drop.insert(ip ? "reason" : "uuid", ip ? "drop" : "00000000-0000-4000-8000-000000000001");
    const auto original = QJsonDocument(QJsonArray{ drop, keep }).toJson(QJsonDocument::Compact) + "\r\n";
    QVERIFY(svWrite(path, original));
    QVERIFY(reopen());
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->item(0)->text(), same);
    QCOMPARE(list->item(1)->text(), same);
    dialogs.input = same;
    add->click();
    QCOMPARE(dialogs.warnings, 4);
    QCOMPARE(list->count(), 2);
    QVERIFY(pages.saveAll());
    QCOMPARE(svRead(path), original);
    list->setCurrentRow(0);
    remove->click();
    dialogs.input = added;
    add->click();
    QVERIFY(reopen());
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->item(1)->text(), added);
    QCOMPARE(svRead(path), original);
    const auto external = original + " ";  // same JSON, different server bytes
    QVERIFY(svWrite(path, external));
    QVERIFY(!pages.saveAll());
    QCOMPARE(dialogs.errors, 2);
    QCOMPARE(svRead(path), external);
    QVERIFY(svWrite(path, original));
    QVERIFY(pages.saveAll());
    const auto saved = QJsonDocument::fromJson(svRead(path)).array();
    QCOMPARE(saved.size(), 2);
    QVERIFY(saved.first().toObject() == keep);
    QCOMPARE(saved.last().toObject().value(key).toString(), added);
    list->setCurrentRow(0);
    remove->click();
    QVERIFY(pages.prepareToClose());
    const auto finalList = QJsonDocument::fromJson(svRead(path)).array();
    QCOMPARE(finalList.size(), 1);
    QVERIFY(finalList.first() == saved.last());
    QCOMPARE(dialogs.other, 0);
}

void ClassicWorkflowTest::serverPropertiesConflictAndRetry()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto path = root.filePath("server.properties");
    ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    ServerPropertyPage page(&instance);
    ServerDialogs dialogs(&page);
    page.opened();
    QVERIFY(page.apply());
    QVERIFY(!QFileInfo::exists(path));
    page.closed();
    const QByteArray bytes("# original\r\n! note\r\nmax-players: 17\r\nmotd=one=two\r\n");
    QVERIFY(svWrite(path, bytes));
    page.opened();
    auto* table = page.findChild<QTableWidget*>();
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 2);
    const auto keys = table->findItems("motd", Qt::MatchExactly);
    QCOMPARE(keys.size(), 1);
    QVERIFY(!(keys.first()->flags() & Qt::ItemIsEditable));
    auto* value = table->item(keys.first()->row(), 1);
    QVERIFY(value && value->text() == "one=two");
    QVERIFY(page.apply());
    QCOMPARE(svRead(path), bytes);
    value->setText(QStringLiteral("本地=edited"));
    const auto external = bytes + "online-mode=true\r\n";
    QVERIFY(svWrite(path, external));
    QVERIFY(!page.apply());
    QCOMPARE(dialogs.errors, 1);
    QVERIFY(dialogs.lastMessage.contains("server.properties"));
    QCOMPARE(svRead(path), external);
    QVERIFY(QFile::remove(path));
    QVERIFY(!page.apply());
    QCOMPARE(dialogs.errors, 2);
    QVERIFY(!QFileInfo::exists(path));
    QVERIFY(svWrite(path, bytes));
    QVERIFY(page.apply());
    PropertiesFile saved;
    QVERIFY(saved.loadFile(path));
    QCOMPARE(saved.value("motd"), QStringLiteral("本地=edited"));
    QCOMPARE(saved.value("max-players"), QStringLiteral("17"));
    value->setText("revised");
    QVERIFY(page.apply());
    QVERIFY(saved.loadFile(path));
    QCOMPARE(saved.value("motd"), QStringLiteral("revised"));
    QVERIFY(svWrite(path, external));
    QVERIFY(page.apply());
    QCOMPARE(svRead(path), external);
}

void ClassicWorkflowTest::serverPropertiesKeepPendingEditAcrossPages()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto path = root.filePath("server.properties");
    QVERIFY(svWrite(path, "motd=before\n"));
    ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    GenericPageProvider provider("SV01");
    provider.addPageCreator([&] { return new ServerPropertyPage(&instance); });
    provider.addPageCreator([&] { return new ServerSettingsPage(&instance); });
    PageContainer pages(&provider, "server-properties");
    ServerDialogs dialogs(&pages);
    auto* table = pages.findChild<QTableWidget*>();
    QVERIFY(table && table->rowCount() == 1 && table->item(0, 1));
    table->item(0, 1)->setText("after");
    QVERIFY(pages.selectPage("server-settings"));
    QCOMPARE(pages.selectedPage()->id(), QStringLiteral("server-settings"));
    QVERIFY(pages.selectPage("server-properties"));
    QCOMPARE(pages.selectedPage()->id(), QStringLiteral("server-properties"));
    QCOMPARE(svRead(path), QByteArray("motd=before\n"));
    QVERIFY(table->item(0, 1));  // reopening may rebuild the table
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("after"));
    QVERIFY(pages.prepareToClose());
    PropertiesFile result;
    QVERIFY(result.loadFile(path));
    QCOMPARE(result.value("motd"), QStringLiteral("after"));
}

void ClassicWorkflowTest::serverYamlEditsAndExternalChanges()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto bukkit = root.filePath("bukkit.yml");
    const auto spigot = root.filePath("spigot.yml");
    const QByteArray before("\xef\xbb\xbf# note\r\nlimits:\r\n  mobs: 4\r\n");
    QVERIFY(svWrite(bukkit, before));
    ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    GenericPageProvider provider("SV01");
    provider.addPageCreator([&] { return new ServerYamlEditorPage(&instance, ServerYamlEditorPage::Bukkit); });
    provider.addPageCreator([&] { return new ServerYamlEditorPage(&instance, ServerYamlEditorPage::Spigot); });
    PageContainer pages(&provider, "server-bukkit");
    ServerDialogs dialogs(&pages);
    const auto editor = [&]() -> QPlainTextEdit* {
        auto* page = dynamic_cast<ServerYamlEditorPage*>(pages.selectedPage());
        return page ? page->findChild<QPlainTextEdit*>() : nullptr;
    };
    auto* first = editor();
    QVERIFY(first && !first->isReadOnly());
    QCOMPARE(first->toPlainText(), QStringLiteral("# note\nlimits:\n  mobs: 4\n"));
    QVERIFY(pages.saveAll());
    QCOMPARE(svRead(bukkit), before);
    first->selectAll();
    const QString edited = QStringLiteral("# 修改\nlimits:\n  mobs: 8\n");
    first->insertPlainText(edited);
    QVERIFY(first->document()->isModified());
    QVERIFY(pages.selectPage("server-spigot"));
    auto* second = editor();
    QVERIFY(second && second != first && second->toPlainText().isEmpty() && !second->placeholderText().isEmpty());
    QVERIFY(pages.selectedPage()->apply());
    QVERIFY(!QFileInfo::exists(spigot));
    const QString created = QStringLiteral("# File not found is a real comment\nsettings:\n  debug: false\n");
    second->insertPlainText(created);
    QVERIFY(pages.selectPage("server-bukkit"));
    QCOMPARE(editor(), first);
    QCOMPARE(first->toPlainText(), edited);
    const auto external = before + "# external\r\n";
    QVERIFY(svWrite(bukkit, external));
    QVERIFY(!pages.prepareToClose());
    QCOMPARE(dialogs.errors, 1);
    QVERIFY(dialogs.lastMessage.contains("bukkit.yml"));
    QCOMPARE(svRead(bukkit), external);
    QVERIFY(first->document()->isModified());
    QVERIFY(!QFileInfo::exists(spigot));  // saveAll stops at the first failing page
    QVERIFY(svWrite(bukkit, before));
    QVERIFY(pages.saveAll());
    QCOMPARE(svRead(bukkit), QByteArray("\xef\xbb\xbf") + edited.toUtf8().replace("\n", "\r\n"));
    QCOMPARE(svRead(spigot), created.toUtf8());
    QVERIFY(!first->document()->isModified() && !second->document()->isModified());
    QVERIFY(pages.selectPage("server-spigot"));
    second->selectAll();
    second->insertPlainText("debug: true\n");
    QVERIFY(QFile::remove(spigot));
    QVERIFY(!pages.saveAll());
    QCOMPARE(dialogs.errors, 2);
    QVERIFY(!QFileInfo::exists(spigot));
    QVERIFY(svWrite(spigot, created.toUtf8()));
    QVERIFY(pages.prepareToClose());
    QCOMPARE(svRead(spigot), QByteArray("debug: true\n"));
}

void ClassicWorkflowTest::serverReadOnlyConfiguration()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto path = root.filePath("bukkit.yml");
    const QByteArray original("port: 1000\n");
    QVERIFY(svWrite(path, original));
    ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    ServerYamlEditorPage page(&instance, ServerYamlEditorPage::Bukkit);
    ServerDialogs dialogs(&page);
    auto* edit = page.findChild<QPlainTextEdit*>();
    QVERIFY(edit);
    {
        const auto perms = QFile::permissions(path);
        auto restore = qScopeGuard([&] { QFile::setPermissions(path, perms); });
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadUser));
#ifdef Q_OS_WIN
        // Also deny replacement of the file while allowing the pre-save snapshot read.
        auto* handle = _wfsopen(path.toStdWString().c_str(), L"rb", _SH_DENYWR);
        QVERIFY(handle);
        auto unlock = qScopeGuard([&] { std::fclose(handle); });
#else
        const auto dirPerms = QFile::permissions(root.path());
        auto restoreDir = qScopeGuard([&] { QFile::setPermissions(root.path(), dirPerms); });
        QVERIFY(QFile::setPermissions(root.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        if (QFileInfo(root.path()).isWritable())
            QSKIP("Effective user can still replace files in a read-only directory");
#endif
        page.opened();
        QCOMPARE(edit->toPlainText(), QString::fromUtf8(original));
        QVERIFY(page.apply());
        edit->selectAll();
        edit->insertPlainText("port: 2000\n");
        QVERIFY(!page.apply());
        QCOMPARE(dialogs.errors, 1);
        QCOMPARE(svRead(path), original);
        QVERIFY(edit->document()->isModified());
    }
    QVERIFY(page.apply());
    QCOMPARE(svRead(path), QByteArray("port: 2000\n"));
}

void ClassicWorkflowTest::serverSettingsArgumentRoundTrip()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto cfg = root.filePath("instance.cfg");
    const QStringList initial{ "-Xms$min_memory", "-Xmx$max_memory", "-jar", QStringLiteral("C:\\游戏 目录\\server file.jar"),
                               QStringLiteral("--note=a \"quoted\" value"), QStringLiteral("C:\\trailing dir\\"), "nogui" };
    QStringList expected = initial;
    expected << "--world" << QStringLiteral("世界 A") << "a&b" << "a'b";
    {
        ServerInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(cfg), root.path());
        instance.setExecutablePath("$java");
        instance.setWorkingDir(root.path());
        instance.setArguments(initial);
        instance.settings()->set("OverrideJavaLocation", true);
        instance.settings()->set("JavaPath", QStringLiteral("C:\\Java Home\\bin\\javaw.exe"));
        instance.settings()->set("MinMemAlloc", 768);
        instance.settings()->set("MaxMemAlloc", 2048);
        ServerSettingsPage page(&instance);
        auto* form = page.findChild<QFormLayout*>();
        QVERIFY(form);
        auto field = [form](int row) -> QLineEdit* {
            auto* item = form->itemAt(row, QFormLayout::FieldRole);
            return item ? qobject_cast<QLineEdit*>(item->widget()) : nullptr;
        };
        auto* args = field(1);
        auto* stop = field(3);
        auto* url = field(5);
        auto* auth = page.findChild<QCheckBox*>();
        QVERIFY(args && stop && url && auth);
        QCOMPARE(QProcess::splitCommand(args->text()), initial);
        QVERIFY(!args->isModified());
        QCOMPARE(stop->text(), QStringLiteral("stop"));
        QVERIFY(!auth->isChecked());
        stop->setText("save-and-stop");
        auth->click();
        url->setText("  https://example.invalid/api  ");
        bool preview = false;
        const auto labels = page.findChildren<QLabel*>();
        for (const auto* label : labels) {
            const auto text = label->text();
            if (text.contains(QStringLiteral("\"C:\\Java Home\\bin\\java.exe\"")) && text.contains("-Xms768 -Xmx2048") &&
                text.contains("save-and-stop") && text.contains("https://example.invalid/api"))
                preview = true;
        }
        QVERIFY(preview);
        // An untouched field must not flatten an empty argument or overwrite a newer model value.
        auto untouched = initial;
        untouched.insert(2, QString());
        instance.setArguments(untouched);
        QVERIFY(page.apply());
        QCOMPARE(instance.arguments(), untouched);
        args->end(false);
        args->insert(QStringLiteral(" --world \"世界 A\" a&b a'b"));
        QVERIFY(args->isModified());
        QVERIFY(page.apply());
        QVERIFY(!args->isModified());
        QCOMPARE(instance.arguments(), expected);
        QVERIFY(!instance.isRunning());
    }
    ServerInstance reopened(APPLICATION->settings(), std::make_unique<INISettingsObject>(cfg), root.path());
    QCOMPARE(reopened.executablePath(), QStringLiteral("$java"));
    QCOMPARE(reopened.arguments(), expected);
    QCOMPARE(reopened.workingDir(), root.path());
    QCOMPARE(reopened.stopCommand(), QStringLiteral("save-and-stop"));
    QVERIFY(reopened.authlibInjectorEnabled());
    QCOMPARE(reopened.authlibInjectorApiUrl(), QStringLiteral("https://example.invalid/api"));
    ServerSettingsPage again(&reopened);
    QVERIFY(again.apply());
    QCOMPARE(reopened.arguments(), expected);
#ifdef Q_OS_WIN
    // Only Python is executed. Never evaluate the server executable, shell, Java or PTY.
    QString python = qEnvironmentVariable("LUNA_TEST_PYTHON");
    if (python.isEmpty())
        python = QStandardPaths::findExecutable("python.exe");
    QVERIFY2(QFileInfo(python).isExecutable(), "Set LUNA_TEST_PYTHON to a Python 3 executable");
    QProcess echo;
    echo.setWorkingDirectory(root.path());
    QStringList probe{ "-I", "-S", "-c", "import json,sys; print(json.dumps(sys.argv[1:]))" };
    probe.append(reopened.arguments());
    echo.start(python, probe);
    QVERIFY2(echo.waitForFinished(10000), qPrintable(echo.errorString()));
    QCOMPARE(echo.exitStatus(), QProcess::NormalExit);
    QCOMPARE(echo.exitCode(), 0);
    const auto reply = QJsonDocument::fromJson(echo.readAllStandardOutput());
    QVERIFY(reply.isArray());
    QVERIFY(reply.array() == QJsonArray::fromStringList(expected));
#endif
}

void ClassicWorkflowTest::serverCreationPageKeepsQuotedArguments()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto jar = root.filePath("dummy server.jar");
    QVERIFY(svWrite(jar, "inert test fixture, not a jar"));
    // The dialog also constructs catalog pages. Keep their Qt network manager on loopback.
    QTcpServer sink;
    QVERIFY(sink.listen(QHostAddress::LocalHost));
    connect(&sink, &QTcpServer::newConnection, &sink, [&] {
        while (auto* socket = sink.nextPendingConnection())
            socket->abort();
    });
    auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    auto* settings = APPLICATION->settings();
    const auto previousTemplate = settings->get("TemplateDir");
    auto restore = qScopeGuard([&] {
        settings->set("TemplateDir", previousTemplate);
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", sink.serverPort()));
    settings->set("TemplateDir", root.filePath("missing"));
    {
        NewInstanceDialog missing(QStringLiteral(""));
        auto* option = missing.findChild<QCheckBox*>("copyTemplateDir");
        QVERIFY(option && !option->isEnabled() && !option->isChecked());
        QVERIFY(!missing.copyTemplateDir());
    }
    settings->set("TemplateDir", root.path());
    NewInstanceDialog dialog(QStringLiteral(""));
    auto* option = dialog.findChild<QCheckBox*>("copyTemplateDir");
    QVERIFY(option && option->isEnabled() && option->isChecked());
    QVERIFY(dialog.copyTemplateDir());
    option->setChecked(false);
    QVERIFY(!dialog.copyTemplateDir());
    option->setChecked(true);
    auto* container = dialog.findChild<PageContainer*>();
    QVERIFY(container && container->selectPage("server"));
    auto* page = dynamic_cast<ServerPage*>(container->selectedPage());
    QVERIFY(page);
    auto* form = page->findChild<QFormLayout*>();
    QVERIFY(form);
    auto* row = form->itemAt(0, QFormLayout::FieldRole);
    auto* field = form->itemAt(1, QFormLayout::FieldRole);
    QVERIFY(row && row->layout() && row->layout()->itemAt(0) && field);
    auto* exe = qobject_cast<QLineEdit*>(row->layout()->itemAt(0)->widget());
    auto* args = qobject_cast<QLineEdit*>(field->widget());
    QVERIFY(exe && args);
    exe->setText(jar);
    args->setText(QStringLiteral("--world \"World 1\" \"C:\\data files\\\" --tag=a\"\"\"b nogui"));
    QVERIFY(option->isHidden());
    QVERIFY(!dialog.copyTemplateDir());
    std::unique_ptr<InstanceTask> task(dialog.extractTask());
    auto* creation = dynamic_cast<ServerInstanceCreationTask*>(task.get());
    QVERIFY(creation && !creation->shouldCopyTemplateDir());
    const auto stage = root.filePath("stage");
    creation->setParentSettings(settings);
    creation->setStagingPath(stage);
    auto result = creation->createInstance();  // construct files only; never start the task
    auto* instance = dynamic_cast<ServerInstance*>(result.get());
    QVERIFY(instance && !instance->isRunning());
    QCOMPARE(instance->executablePath(), QStringLiteral("$java"));
    const QStringList expected{ "-jar", "dummy server.jar", "--world", "World 1", "C:\\data files\\", "--tag=a\"b", "nogui" };
    QCOMPARE(instance->arguments(), expected);
    QCOMPARE(svRead(QDir(stage).filePath("dummy server.jar")), svRead(jar));
    QVERIFY(QFileInfo::exists(QDir(stage).filePath("mmc-pack.json")));
    QVERIFY(!QFileInfo::exists(QDir(stage).filePath("eula.txt")));
}
