// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::worldToolsConfiguration()
{
    auto* settings = APPLICATION->settings();
    QVERIFY(settings->contains("WorldTools"));
    QVariantMap original;
    for (const auto& key : QStringList{ "WorldTools", "JProfilerPath", "JVisualVMPath", "MCEditPath", "JsonEditor",
                                        "CurseForgeExternalToolEnabled", "CurseForgeExternalToolPath" }) {
        if (settings->contains(key))
            original.insert(key, settings->get(key));
    }
    const bool nonNative = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard([&] {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nonNative);
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            if (it.value().isValid())
                settings->set(it.key(), it.value());
            else
                settings->reset(it.key());
        }
    });
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    settings->reset("WorldTools");
    QCOMPARE(settings->get("WorldTools").toString(), QStringLiteral("{}"));

    ExternalToolsPage editor;
    auto* tree = editor.findChild<QTreeWidget*>("worldToolTree");
    auto* add = editor.findChild<QPushButton*>("worldToolAddBtn");
    auto* remove = editor.findChild<QPushButton*>("worldToolRemoveBtn");
    QVERIFY(tree && add && remove);
    QCOMPARE(tree->columnCount(), 3);
    QCOMPARE(tree->topLevelItemCount(), 0);
    editor.show();
    add->click();
    QCOMPARE(tree->topLevelItemCount(), 1);
    auto* first = tree->topLevelItem(0);
    QCOMPARE(tree->currentItem(), first);
    QVERIFY(first->flags().testFlag(Qt::ItemIsEditable));
    auto* browse = qobject_cast<QPushButton*>(tree->itemWidget(first, 2));
    QVERIFY(browse);
    tree->setCurrentItem(first, 1); // Finish the automatic name edit before browsing.

    // Exercise the actual per-row file picker. Never execute this test binary.
    const auto executable = QCoreApplication::applicationFilePath();
    int dialogs = 0;
    bool unexpectedWarning = false;
    QTimer picker;
    connect(&picker, &QTimer::timeout, &editor, [&] {
        auto* modal = QApplication::activeModalWidget();
        if (auto* dialog = qobject_cast<QFileDialog*>(modal)) {
            if (++dialogs > 1) {
                dialog->reject();
                return;
            }
            dialog->setDirectory(QFileInfo(executable).absolutePath());
            dialog->selectFile(executable);
            if (auto* line = dialog->findChild<QLineEdit*>("fileNameEdit"))
                line->setText(executable);
            static_cast<QDialog*>(dialog)->accept();
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            unexpectedWarning = true;
            box->accept();
        }
    });
    picker.start(50);
    browse->click();
    QCOMPARE(dialogs, 1);
    QVERIFY(!unexpectedWarning);
    QCOMPARE(first->text(0), QFileInfo(executable).baseName());
    const auto generated = Commandline::splitArgs(first->text(1));
    QCOMPARE(generated.size(), 2);
    QCOMPARE(QFileInfo(generated.first()).canonicalFilePath(), QFileInfo(executable).canonicalFilePath());
    QCOMPARE(generated.last(), QStringLiteral("${WORLD_PATH}"));
    const auto templateCommand = first->text(1);
    const QString label = QStringLiteral("地图 & Tool");
    first->setText(0, label);
    browse->click(); // Cancel must not touch the existing row.
    QCOMPARE(dialogs, 2);
    QCOMPARE(first->text(0), label);
    QCOMPARE(first->text(1), templateCommand);

    const auto append = [&](const QString& name, const QString& command) {
        const int index = tree->topLevelItemCount();
        add->click();
        QCOMPARE(tree->topLevelItemCount(), index + 1);
        auto* item = tree->topLevelItem(index);
        tree->setCurrentItem(item, 1);
        item->setText(0, name);
        item->setText(1, command);
    };
    append(" remove one ", "one");
    append(" remove two ", "two");
    append("  ", "ignored");
    append("no command", "  ");
    const QString replacement = QStringLiteral("probe --world=${WORLD_PATH} \"two words\"");
    append("  " + label + "  ", "  " + replacement + "  ");
    QCOMPARE(tree->topLevelItemCount(), 6);
    tree->clearSelection();
    tree->topLevelItem(1)->setSelected(true);
    tree->topLevelItem(2)->setSelected(true);
    remove->click();
    QCOMPARE(tree->topLevelItemCount(), 4);
    QCOMPARE(settings->get("WorldTools").toString(), QStringLiteral("{}"));
    QVERIFY(editor.apply());
    QVERIFY(!unexpectedWarning);
    const auto object = QJsonDocument::fromJson(settings->get("WorldTools").toString().toUtf8()).object();
    QCOMPARE(object.size(), 1);
    QCOMPARE(object.value(label).toString(), replacement);

    ExternalToolsPage reopened;
    auto* loaded = reopened.findChild<QTreeWidget*>("worldToolTree");
    QVERIFY(loaded);
    QCOMPARE(loaded->topLevelItemCount(), 1);
    QCOMPARE(loaded->topLevelItem(0)->text(0), label);
    QCOMPARE(loaded->topLevelItem(0)->text(1), replacement);
    QVERIFY(loaded->itemWidget(loaded->topLevelItem(0), 2));
    loaded->topLevelItem(0)->setSelected(true);
    auto* erase = reopened.findChild<QPushButton*>("worldToolRemoveBtn");
    QVERIFY(erase);
    erase->click();
    QVERIFY(reopened.apply());
    QCOMPARE(settings->get("WorldTools").toString(), QStringLiteral("{}"));
}

void ClassicWorkflowTest::worldToolsSelectionAndExecution()
{
    auto* settings = APPLICATION->settings();
    QVERIFY(settings->contains("WorldTools"));
    QVariantMap original;
    for (const auto& key : QStringList{ "WorldTools", "JProfilerPath", "JVisualVMPath", "MCEditPath", "JsonEditor",
                                        "CurseForgeExternalToolEnabled", "CurseForgeExternalToolPath" }) {
        if (settings->contains(key))
            original.insert(key, settings->get(key));
    }
    const QString visibility = QStringLiteral("WideBarVisibility_worlds");
    settings->getOrRegisterSetting(visibility);
    original.insert(visibility, settings->get(visibility));
    const auto restore = qScopeGuard([&] {
        for (auto it = original.cbegin(); it != original.cend(); ++it) {
            if (it.value().isValid())
                settings->set(it.key(), it.value());
            else
                settings->reset(it.key());
        }
    });
    settings->reset("WorldTools");
    QTemporaryDir root;
    QVERIFY(root.isValid());
    MinecraftInstance instance(settings, std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    const auto worlds = instance.worldList();
    const QString alpha = worlds->dir().filePath(QStringLiteral("A 世界 & one"));
    const QString beta = worlds->dir().filePath(QStringLiteral("B O'Brien two"));
    // Gzipped NBT: root compound -> Data -> LevelName. Reverse display and folder order.
    const auto makeWorld = [](const QString& path, const QByteArray& title) {
        QByteArray nbt = QByteArray::fromHex("0a00000a0004446174610800094c6576656c4e616d65");
        nbt.append(char(0)).append(char(title.size())).append(title).append(2, char(0));
        QByteArray compressed;
        QFile level(QDir(path).filePath("level.dat"));
        return QDir().mkpath(path) && GZip::zip(nbt, compressed) && level.open(QIODevice::WriteOnly)
               && level.write(compressed) == compressed.size();
    };
    QVERIFY(makeWorld(alpha, "Zulu"));
    QVERIFY(makeWorld(beta, "Alpha"));

    QString python = qEnvironmentVariable("LUNA_TEST_PYTHON");
    if (python.isEmpty()) {
#ifdef Q_OS_WIN
        python = QStandardPaths::findExecutable("python.exe");
#else
        python = QStandardPaths::findExecutable("python3");
#endif
    }
    QVERIFY2(QFileInfo(python).isExecutable(), "Set LUNA_TEST_PYTHON to a Python 3 executable");
    const auto probe = root.filePath(QStringLiteral("world probe.py"));
    QFile script(probe);
    QVERIFY(script.open(QIODevice::WriteOnly));
    const QByteArray source =
        "import json, os, pathlib, sys\n"
        "out = pathlib.Path(__file__).with_name(sys.argv[1] + '.json')\n"
        "tmp = out.with_suffix('.tmp')\n"
        "tmp.write_text(json.dumps([os.getcwd(), *sys.argv[2:]]), encoding='utf-8')\n"
        "tmp.replace(out)\n";
    QCOMPARE(script.write(source), source.size());
    script.close();
    const auto command = [&](const QString& tag) {
        return QStringLiteral("\"%1\" -I -B \"%2\" %3 ${WORLD_PATH} --world=${WORLD_PATH} \"two words\" & literal")
            .arg(QDir::fromNativeSeparators(python), QDir::fromNativeSeparators(probe), tag);
    };
    const auto readResult = [&](const QString& tag) {
        QFile file(root.filePath(tag + ".json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).array() : QJsonArray{};
    };
    const auto matches = [&](const QString& tag, const QString& folder) {
        const auto actual = readResult(tag);
        const auto native = QDir::toNativeSeparators(QFileInfo(folder).absoluteFilePath());
        return actual.size() == 6 && QFileInfo(actual.at(0).toString()).canonicalFilePath() == QFileInfo(folder).canonicalFilePath()
               && actual.at(1).toString() == native && actual.at(2).toString() == "--world=" + native
               && actual.at(3).toString() == "two words" && actual.at(4).toString() == "&" && actual.at(5).toString() == "literal";
    };

    WorldListPage page(&instance, worlds.get());
    page.openedImpl();
    auto* view = page.findChild<QTreeView*>("worldTreeView");
    auto* tools = page.findChild<QAction*>("actionWorldTools");
    auto* bar = page.findChild<WideBar*>("toolBar");
    QVERIFY(view && tools && tools->menu() && bar);
    std::unique_ptr<QMenu> context(bar->createContextMenu(&page));
    QVERIFY(context->actions().contains(tools));
    auto* menu = tools->menu();
    QCOMPARE(menu->actions().size(), 3);
    QVERIFY(!menu->actions().first()->isEnabled());
    QVERIFY(menu->actions().at(1)->isSeparator());
    QVERIFY(menu->actions().last()->isEnabled());
    QVERIFY(!tools->isEnabled());
    QTRY_COMPARE(worlds->rowCount(), 2);
    QCOMPARE(worlds->index(0, 0).data(WorldList::NameRole).toString(), QStringLiteral("Zulu"));
    view->sortByColumn(WorldList::NameColumn, Qt::AscendingOrder);
    auto* selection = view->selectionModel();
    const auto selectRow = [&](int row) {
        selection->setCurrentIndex(view->model()->index(row, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    };
    selectRow(0);
    QCOMPARE(selection->currentIndex().data(WorldList::NameRole).toString(), QStringLiteral("Alpha"));
    QVERIFY(tools->isEnabled());
    selection->select(view->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    QVERIFY(!tools->isEnabled());
    selection->clearSelection();
    QVERIFY(selection->currentIndex().isValid());
    QVERIFY(!tools->isEnabled());
    selectRow(0);

    // Dismiss every modal, including unexpected errors, so a regression fails instead of blocking CI.
    int questions = 0;
    QStringList warnings;
    bool allow = false;
    bool changeSelection = false;
    QTimer dialogs;
    connect(&dialogs, &QTimer::timeout, &page, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box)
            return;
        if (box->icon() == QMessageBox::Question) {
            ++questions;
            if (changeSelection)
                selectRow(1);
            if (auto* button = box->button(allow ? QMessageBox::Yes : QMessageBox::No)) {
                button->click();
                return;
            }
        }
        warnings.append(box->text());
        box->accept();
    });
    dialogs.start(20);
    ExternalToolsPage editor;
    auto* tree = editor.findChild<QTreeWidget*>("worldToolTree");
    auto* add = editor.findChild<QPushButton*>("worldToolAddBtn");
    QVERIFY(tree && add);
    add->click();
    QCOMPARE(tree->topLevelItemCount(), 1);
    auto* item = tree->topLevelItem(0);
    tree->setCurrentItem(item, 1);
    item->setText(0, "Map & Probe");
    item->setText(1, command("first"));
    QVERIFY(editor.apply());
    QCOMPARE(menu->actions().size(), 1);
    QCOMPARE(menu->actions().first()->text(), QStringLiteral("Map && Probe"));
    menu->actions().first()->trigger();
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    QTRY_VERIFY_WITH_TIMEOUT(matches("first", beta), 10000);
    QCOMPARE(questions, 0);

    instance.setRunning(true);
    // A retained submenu action must also recheck the selection, even if its parent is disabled.
    item->setText(1, command("invalid-selection"));
    QVERIFY(editor.apply());
    QCOMPARE(menu->actions().size(), 1);
    selection->select(view->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    menu->actions().first()->trigger();
    selection->clearSelection();
    menu->actions().first()->trigger();
    QCOMPARE(questions, 0);
    selectRow(0);
    item->setText(1, command("denied"));
    QVERIFY(editor.apply());
    menu->actions().first()->trigger();
    QCOMPARE(questions, 1);
    allow = true;
    changeSelection = true;
    item->setText(1, command("stale"));
    QVERIFY(editor.apply());
    menu->actions().first()->trigger();
    QCOMPARE(questions, 2);
    changeSelection = false;
    item->setText(1, command("approved"));
    QVERIFY(editor.apply());
    menu->actions().first()->trigger();
    QCOMPARE(questions, 3);
    QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
    QTRY_VERIFY_WITH_TIMEOUT(matches("approved", alpha), 10000);
    instance.setRunning(false);

    item->setText(1, "\"\"");
    QVERIFY(editor.apply());
    menu->actions().first()->trigger();
    QCOMPARE(warnings.size(), 1);
    item->setText(1, QStringLiteral("\"%1\"").arg(root.filePath("missing tool.exe")));
    QVERIFY(editor.apply());
    menu->actions().first()->trigger();
    QCOMPARE(warnings.size(), 2);
    QVERIFY(!warnings.first().isEmpty() && !warnings.last().isEmpty() && warnings.first() != warnings.last());
    // Keep the stale model row deliberately: losing the directory must fail before command parsing.
    worlds->stopWatching();
    selectRow(0);
    QVERIFY(QDir().rename(beta, root.filePath("moved world")));
    item->setText(1, "\"\"");
    QVERIFY(editor.apply());
    QVERIFY(tools->isEnabled());
    menu->actions().first()->trigger();
    QCOMPARE(warnings.size(), 3);
    QVERIFY(!warnings.last().isEmpty() && warnings.last() != warnings.at(0) && warnings.last() != warnings.at(1));
    QVERIFY(worlds->update());
    QCOMPARE(worlds->rowCount(), 1);
    QVERIFY(!tools->isEnabled());
    settings->reset("WorldTools");
    QCOMPARE(menu->actions().size(), 3);
    QVERIFY(!menu->actions().first()->isEnabled());
    settings->set("WorldTools", QStringLiteral("{\"  \":\"ignored\",\"bad\":17,\" valid \":\"test\"}"));
    QCOMPARE(menu->actions().size(), 1);
    QCOMPARE(menu->actions().first()->text(), QStringLiteral("valid"));
    QVERIFY(!tools->isEnabled());
    QVERIFY(!QFileInfo::exists(root.filePath("invalid-selection.json")));
    QVERIFY(!QFileInfo::exists(root.filePath("denied.json")));
    QVERIFY(!QFileInfo::exists(root.filePath("stale.json")));
    page.closedImpl();
}
