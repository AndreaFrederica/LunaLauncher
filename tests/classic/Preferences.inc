// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::launcherDoubleClickEditsInstance()
{
    QTemporaryDir store;
    QVERIFY(store.isValid());
    const QString id = QStringLiteral("L11-double-click");
    QVERIFY(QDir(store.path()).mkdir(id));
    const QDir root(store.filePath(id));
    QFile cfg(root.filePath("instance.cfg"));
    QVERIFY(cfg.open(QIODevice::WriteOnly));
    QVERIFY(cfg.write("[General]\nInstanceType=OneSix\nname=L11 double click\n") > 0);
    cfg.close();
    QFile pack(root.filePath("mmc-pack.json"));
    QVERIFY(pack.open(QIODevice::WriteOnly));
    QVERIFY(pack.write(R"({"formatVersion":1,"components":[]})") > 0);
    pack.close();

    auto* instances = APPLICATION->instances();
    auto* settings = APPLICATION->settings();
    const auto stores = instances->instanceDirectories();
    const auto selected = settings->get("SelectedInstance");
    const auto state = settings->get("MainWindowState");
    const auto consoleState = settings->get("ConsoleWindowState");
    const auto consoleGeometry = settings->get("ConsoleWindowGeometry");
    const auto edit = settings->get("EditInstanceOnDoubleClick");
    // Keep unrelated requests local while checking the edit action.
    const auto news = settings->get("ShowNewsBar");
    QTcpServer sink;
    QVERIFY(sink.listen(QHostAddress::LocalHost));
    connect(&sink, &QTcpServer::newConnection, &sink, [&sink] { sink.nextPendingConnection()->abort(); });
    auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    auto restore = qScopeGuard([&] {
        APPLICATION->updateIsRunning(false);
        instances->setPrismStores(stores);
        settings->set("SelectedInstance", selected);
        settings->set("MainWindowState", state);
        settings->set("ConsoleWindowState", consoleState);
        settings->set("ConsoleWindowGeometry", consoleGeometry);
        settings->set("EditInstanceOnDoubleClick", edit);
        settings->set("ShowNewsBar", news);
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", sink.serverPort()));
    instances->setPrismStores({ store.path() });
    QVERIFY(instances->getInstanceById(id));
    // Block Application::launch before it can queue a LaunchController, even on a regression.
    APPLICATION->updateIsRunning(true);
    settings->set("EditInstanceOnDoubleClick", false);
    LauncherPage page;
    auto* toggle = page.findChild<QCheckBox*>("editInstanceOnDoubleClick");
    QVERIFY(toggle && !toggle->isChecked());

    struct DoubleClickStyle final : QProxyStyle {
        int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget, QStyleHintReturn* data) const override
        {
            return hint == SH_ItemView_ActivateItemOnSingleClick ? 0 : QProxyStyle::styleHint(hint, option, widget, data);
        }
    } style;
    // Register the main window so closing the editor cannot terminate the test host.
    // The isolated profile intentionally lives below QDir::tempPath().
    QTimer::singleShot(0, this, [] {
        if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            warning && warning->text().contains(QDir::tempPath()) && warning->standardButtons() == QMessageBox::Ok)
            warning->accept();
    });
    auto& window = *APPLICATION->showMainWindow();
    const auto hideWindow = qScopeGuard([&] { window.hide(); });
    auto* view = window.findChild<InstanceView*>();
    QVERIFY(view && view->model());
    const auto resetStyle = qScopeGuard([&] { view->setStyle(nullptr); });
    view->setStyle(&style);
    window.resize(1000, 700);
    window.show();
    QSignalSpy activated(view, &InstanceView::activated);
    QSignalSpy doubled(view, &InstanceView::doubleClicked);
    auto editor = [&]() -> InstanceWindow* {
        for (auto* widget : QApplication::topLevelWidgets()) {
            auto* candidate = qobject_cast<InstanceWindow*>(widget);
            if (candidate && candidate->instanceId() == id)
                return candidate;
        }
        return nullptr;
    };
    auto closeEditor = qScopeGuard([&] {
        if (auto* opened = editor()) {
            opened->close();
            QCoreApplication::sendPostedEvents(opened, QEvent::DeferredDelete);
        }
    });
    QVERIFY(!editor());
    for (int attempt = 1; attempt <= 2; ++attempt) {
        const auto matches = view->model()->match(view->model()->index(0, 0), InstanceList::InstanceIDRole, id, 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        const auto index = matches.first();
        view->scrollTo(index);
        QTRY_VERIFY_WITH_TIMEOUT(!view->visualRect(index).isEmpty(), 2000);
        const auto point = view->visualRect(index).center();
        QCOMPARE(view->indexAt(point), index);
        // InstanceView requires the first press on the same item before the double click.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(activated.count(), attempt - 1);
        QVERIFY(!editor());
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(doubled.count(), attempt);
        QCOMPARE(activated.count(), attempt);
        QCOMPARE(activated.last().first().toModelIndex().data(InstanceList::InstanceIDRole).toString(), id);
        if (attempt == 1) {
            QVERIFY(!editor());
            toggle->click();
            QVERIFY(!settings->get("EditInstanceOnDoubleClick").toBool());
            QVERIFY(page.apply());
            QVERIFY(settings->get("EditInstanceOnDoubleClick").toBool());
            APPLICATION->globalSettingsApplied();
        }
    }
    QVERIFY(editor() && editor()->isVisible());
    LauncherPage reopened;
    auto* saved = reopened.findChild<QCheckBox*>("editInstanceOnDoubleClick");
    QVERIFY(saved && saved->isChecked());
    saved->click();
    QVERIFY(reopened.apply());
    QVERIFY(!settings->get("EditInstanceOnDoubleClick").toBool());
}

void ClassicWorkflowTest::launcherBackgroundPreference()
{
    auto* settings = APPLICATION->settings();
    const auto enabled = settings->get("EnableCat");
    const auto visible = settings->get("TheCat");
    const auto state = settings->get("MainWindowState");
    const auto news = settings->get("ShowNewsBar");
    QTcpServer sink;
    QVERIFY(sink.listen(QHostAddress::LocalHost));
    connect(&sink, &QTcpServer::newConnection, &sink, [&sink] { sink.nextPendingConnection()->abort(); });
    auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    auto restore = qScopeGuard([&] {
        settings->set("EnableCat", enabled);
        settings->set("TheCat", visible);
        settings->set("MainWindowState", state);
        settings->set("ShowNewsBar", news);
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", sink.serverPort()));
    // A stale visible bit must not survive a disabled master switch at startup.
    settings->set("EnableCat", false);
    settings->set("TheCat", true);
    MainWindow window;
    auto* view = window.findChild<InstanceView*>();
    auto* action = window.findChild<QAction*>("actionCAT");
    QVERIFY(view && action && action->isCheckable());
    QVERIFY(!action->isVisible() && !action->isChecked());
    QVERIFY(!settings->get("TheCat").toBool());
    QVERIFY(!view->findChild<CatPainter*>());

    AppearancePage page;
    auto* toggle = page.findChild<QCheckBox*>("enableCatCheckBox");
    auto* controls = page.findChild<QWidget*>("catSettingsBox");
    auto* preview = page.findChild<QWidget*>("catPreview");
    QVERIFY(toggle && controls && preview);
    QVERIFY(!toggle->isChecked() && !controls->isEnabled() && !preview->isEnabled());
    toggle->click();
    QVERIFY(controls->isEnabled() && preview->isEnabled());
    QVERIFY(!settings->get("EnableCat").toBool());
    QVERIFY(page.apply());
    APPLICATION->globalSettingsApplied();
    QVERIFY(settings->get("EnableCat").toBool());
    QVERIFY(action->isVisible() && !action->isChecked());
    QVERIFY(!view->findChild<CatPainter*>());

    action->trigger();
    QVERIFY(action->isChecked() && settings->get("TheCat").toBool());
    QCOMPARE(view->findChildren<CatPainter*>().size(), 1);
    action->trigger();
    QVERIFY(!action->isChecked() && !settings->get("TheCat").toBool());
    QVERIFY(!view->findChild<CatPainter*>());
    action->trigger();
    QVERIFY(view->findChild<CatPainter*>());
    toggle->click();
    QVERIFY(!controls->isEnabled() && !preview->isEnabled());
    QVERIFY(settings->get("EnableCat").toBool() && settings->get("TheCat").toBool());
    QVERIFY(page.apply());
    QVERIFY(!settings->get("EnableCat").toBool() && !settings->get("TheCat").toBool());
    APPLICATION->globalSettingsApplied();
    QVERIFY(!action->isVisible() && !action->isChecked());
    QVERIFY(!view->findChild<CatPainter*>());
    toggle->click();
    QVERIFY(page.apply());
    APPLICATION->globalSettingsApplied();
    QVERIFY(action->isVisible() && !action->isChecked());
    QVERIFY(!view->findChild<CatPainter*>());
}

void ClassicWorkflowTest::nativeLibrarySelection()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto* global = APPLICATION->settings();
    struct Library {
        QString name, binary, property;
        QString& detected;
        QString original;
    };
    Library libs[] = {
        { "OpenAL", BuildConfig.OPENAL_LIBRARY_NAME, "-Dorg.lwjgl.openal.libname=", APPLICATION->m_detectedOpenALPath, {} },
        { "GLFW", BuildConfig.GLFW_LIBRARY_NAME, "-Dorg.lwjgl.glfw.libname=", APPLICATION->m_detectedGLFWPath, {} },
        { "SDL", BuildConfig.SDL_LIBRARY_NAME, "-Dorg.lwjgl.sdl.libname=", APPLICATION->m_detectedSDLPath, {} },
    };
    QVariantMap saved;
    for (auto& lib : libs) {
        lib.original = lib.detected;
        for (const auto& key : QStringList{ "UseNative" + lib.name, "Custom" + lib.name + "Path" }) {
            QVERIFY2(global->contains(key), qPrintable(key));
            saved.insert(key, global->get(key));
        }
    }
    const auto restore = qScopeGuard([&] {
        for (auto& lib : libs)
            lib.detected = lib.original;
        for (auto it = saved.cbegin(); it != saved.cend(); ++it)
            global->set(it.key(), it.value());
    });
    // Check real startup wiring separately from deterministic selection fixtures.
    APPLICATION->detectLibraries();
    for (auto& lib : libs) {
        QVERIFY(!lib.binary.isEmpty());
#ifdef Q_OS_LINUX
        QCOMPARE(lib.detected, LibraryUtils::find(lib.binary));
#else
        QVERIFY(lib.detected.isEmpty());
#endif
        QCOMPARE(lib.original, lib.detected);
        global->set("UseNative" + lib.name, false);
        global->set("Custom" + lib.name + "Path", QStringLiteral(""));
        lib.detected.clear();
    }
    MinecraftInstance instance(global, std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    QVERIFY(instance.getPackProfile() && instance.getPackProfile()->getProfile());
    auto arguments = [&] {
        QStringList selected;
        for (const auto& arg : instance.extraArguments()) {
            if (arg.startsWith("-Dorg.lwjgl.") && arg.contains(".libname="))
                selected.append(arg);
        }
        selected.sort();
        return selected;
    };
    QStringList automatic, custom, overridden;
    for (auto& lib : libs) {
        global->set("UseNative" + lib.name, true);
        QCOMPARE(arguments(), automatic); // no detection for this library yet
        lib.detected = root.path();
        QCOMPARE(arguments(), automatic); // detected directory is not a library
        lib.detected = root.filePath("auto " + lib.name);
        QCOMPARE(arguments(), automatic); // stale detection before file creation
        for (const auto& path : QStringList{ lib.detected, root.filePath("global " + lib.name), root.filePath("local " + lib.name) }) {
            QFile fixture(path);
            QVERIFY(fixture.open(QIODevice::WriteOnly)); // path only; never load it
        }
        automatic.append(lib.property + lib.detected);
        automatic.sort();
        QCOMPARE(arguments(), automatic);
        custom.append(lib.property + root.filePath("global " + lib.name));
        overridden.append(lib.property + root.filePath("local " + lib.name));
    }
    custom.sort();
    overridden.sort();
    MinecraftSettingsWidget page(&instance);
    auto* group = page.findChild<QGroupBox*>("nativeWorkaroundsGroupBox");
    QVERIFY(group && !group->isChecked());
    for (const auto& lib : libs) {
        auto* edit = page.findChild<QLineEdit*>("lineEdit" + lib.name + "Path");
        auto* check = page.findChild<QCheckBox*>("useNative" + lib.name + "Check");
        QVERIFY(edit && check && check->isChecked() && edit->text().isEmpty());
#ifdef Q_OS_LINUX
        QCOMPARE(edit->placeholderText(), lib.detected);
#else
        QVERIFY(edit->placeholderText().contains(lib.binary));
#endif
        global->set("Custom" + lib.name + "Path", "  " + root.filePath("global " + lib.name) + "  ");
    }
    QCOMPARE(arguments(), custom);
    page.loadSettings();
    group->setChecked(true);
    for (const auto& lib : libs) {
        auto* edit = page.findChild<QLineEdit*>("lineEdit" + lib.name + "Path");
        auto* check = page.findChild<QCheckBox*>("useNative" + lib.name + "Check");
        QCOMPARE(edit->text(), root.filePath("global " + lib.name));
        check->setChecked(false);
        QVERIFY(!edit->isEnabled());
        check->setChecked(true);
        QVERIFY(edit->isEnabled());
        edit->setText(root.filePath("local " + lib.name));
    }
    page.saveSettings();
    QVERIFY(instance.settings()->get("OverrideNativeWorkarounds").toBool());
    QCOMPARE(arguments(), overridden);
    for (const auto& lib : libs) {
        auto* edit = page.findChild<QLineEdit*>("lineEdit" + lib.name + "Path");
        auto* check = page.findChild<QCheckBox*>("useNative" + lib.name + "Check");
        auto remaining = overridden;
        const auto local = root.filePath("local " + lib.name);
        QVERIFY(remaining.removeOne(lib.property + local));
        check->setChecked(false);
        page.saveSettings();
        QCOMPARE(arguments(), remaining);
        check->setChecked(true);
        for (const auto& bad : QStringList{ root.path(), root.filePath("missing") }) {
            edit->setText(bad);
            page.saveSettings();
            QCOMPARE(arguments(), remaining); // invalid explicit path must not fall back
        }
        edit->setText("   ");
        page.saveSettings();
        remaining.append(lib.property + lib.detected);
        remaining.sort();
        QCOMPARE(arguments(), remaining);
        edit->setText(local);
        page.saveSettings();
        QCOMPARE(arguments(), overridden);
    }
    group->setChecked(false);
    page.saveSettings();
    QVERIFY(!instance.settings()->get("OverrideNativeWorkarounds").toBool());
    QCOMPARE(arguments(), custom);
    // Reopen the gate without writing the widget values: stale overrides must be gone.
    instance.settings()->set("OverrideNativeWorkarounds", true);
    QCOMPARE(arguments(), custom);
    instance.settings()->reset("OverrideNativeWorkarounds");
    for (const auto& lib : libs)
        global->reset("Custom" + lib.name + "Path");
    QCOMPARE(arguments(), automatic);
    for (const auto& lib : libs)
        global->reset("UseNative" + lib.name);
    QCOMPARE(arguments(), QStringList{});
}

void ClassicWorkflowTest::resourceColumnsPerModPage()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto cfg = root.filePath("instance.cfg");
    const QStringList ids{ "mods", "coremods", "nilmods" };
    const auto prefix = [](const QString& id) { return QStringLiteral("UI/%1_Page/").arg(id); };
    const auto legacyKey = prefix("mods") + "Columns";

    // cb2a6215d: Enable, Image, Name, Version, Last Modified, Provider, ...,
    // Required By. Do not derive the old logical positions from the new enum.
    QString legacy;
    {
        QStandardItemModel oldModel(0, 13);
        QHeaderView oldHeader(Qt::Horizontal);
        oldHeader.setModel(&oldModel);
        oldHeader.setStretchLastSection(false);
        oldHeader.setSectionResizeMode(2, QHeaderView::Stretch);
        oldHeader.moveSection(3, 1);
        oldHeader.resizeSection(3, 173);
        oldHeader.setSortIndicator(3, Qt::DescendingOrder);
        oldHeader.hideSection(3);
        legacy = QString::fromUtf8(oldHeader.saveState().toBase64());
        QVERIFY(!legacy.isEmpty());

        QSettings seed(cfg, QSettings::IniFormat);
        seed.setFallbacksEnabled(false);
        seed.setValue("ConfigVersion", "1.3");
        seed.setValue(legacyKey, legacy);  // No private legacy layout for coremods or nilmods.
        for (const auto& id : ids) {
            seed.setValue(prefix(id) + "ColumnsOverride", true);
            seed.setValue(prefix(id) + "ColumnsVisibility",
                          Json::fromMap({ { "Version", true }, { "Last Modified", true }, { "Provider", true },
                                          { "File Name", true }, { "Image", id == "coremods" } }));
        }
        seed.sync();
        QCOMPARE(seed.status(), QSettings::NoError);
    }

    struct Layout {
        int versionWidth;
        int filePosition;
        QString sortKey;
        Qt::SortOrder direction;
    };
    const Layout migrated{ 173, 12, "Version", Qt::DescendingOrder };
    Layout layouts[] = { { 191, 2, "File Name", Qt::AscendingOrder },
                         { 227, 3, "Last Modified", Qt::DescendingOrder },
                         { 263, 4, "Provider", Qt::AscendingOrder } };
    const Layout coreEdit{ 311, 5, "Version", Qt::AscendingOrder };

    // First migrate and edit all three pages, then change only coremods.
    // Each pass discards the previous views, models AND settings object.
    for (int pass = 0; pass < 3; ++pass) {
        MinecraftInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(cfg), root.path());
        auto* settings = instance.settings();
        const auto mods = instance.loaderModList();
        const auto core = instance.coreModList();
        const auto nil = instance.nilModList();
        ModFolderPage modsPage(&instance, mods.get());
        CoreModFolderPage corePage(&instance, core.get());
        NilModFolderPage nilPage(&instance, nil.get());
        ModFolderPage* pages[] = { &modsPage, &corePage, &nilPage };
        ModFolderModel* models[] = { mods.get(), core.get(), nil.get() };

        for (int i = 0; i < ids.size(); ++i) {
            const auto key = prefix(ids.at(i));
            QCOMPARE(pages[i]->id(), ids.at(i));
            QCOMPARE(models[i]->id(), ids.at(i));
            auto* tree = pages[i]->findChild<QTreeView*>("treeView");
            QVERIFY(tree && tree->isSortingEnabled());
            auto* proxy = qobject_cast<QSortFilterProxyModel*>(tree->model());
            QVERIFY(proxy && proxy->sourceModel() == models[i]);
            auto* header = tree->header();
            const auto names = models[i]->columnNames(false);
            QCOMPARE(header->count(), names.size());
            QVERIFY(!names.contains("Image"));
            QCOMPARE(tree->property("showResourceImages").toBool(), ids.at(i) == "coremods");
            const int version = names.indexOf("Version");
            const int file = names.indexOf("File Name");
            QVERIFY(version >= 0 && file >= 0);
            QVERIFY(!header->isSectionHidden(version) && !header->isSectionHidden(file));
            QCOMPARE(header->sectionResizeMode(version), QHeaderView::Interactive);

            const auto expected = pass == 0 ? migrated : layouts[i];
            const int sort = names.indexOf(expected.sortKey);
            QVERIFY(sort >= 0 && !header->isSectionHidden(sort));
            QCOMPARE(header->sectionSize(version), expected.versionWidth);
            QCOMPARE(header->visualIndex(version), 1);
            QCOMPARE(header->visualIndex(file), expected.filePosition);
            QCOMPARE(header->sortIndicatorSection(), sort);
            QCOMPARE(header->sortIndicatorOrder(), expected.direction);
            QCOMPARE(proxy->sortColumn(), sort);
            QCOMPARE(proxy->sortOrder(), expected.direction);

            const auto savedWidth = [&] {
                return Json::toMap(settings->get(key + "ColumnSizes").toString()).value("Version").toInt();
            };
            const auto savedOrder = [&] { return settings->get(key + "ColumnOrder").toString().split('|'); };
            const auto sortValue = [](const Layout& layout) {
                return layout.sortKey + (layout.direction == Qt::AscendingOrder ? " ^" : " v");
            };
            QCOMPARE(savedWidth(), expected.versionWidth);
            QCOMPARE(savedOrder().indexOf("File Name"), expected.filePosition);
            QCOMPARE(settings->get(key + "SortColumn").toString(), sortValue(expected));
            if (pass == 2 || (pass == 1 && ids.at(i) != "coremods"))
                continue;

            // Check each signal before another operation can incidentally save the same state.
            if (pass == 1)
                layouts[i] = coreEdit;
            const auto& next = layouts[i];
            header->resizeSection(version, next.versionWidth);
            QCOMPARE(savedWidth(), next.versionWidth);
            header->moveSection(header->visualIndex(file), next.filePosition);
            QCOMPARE(savedOrder().indexOf("File Name"), next.filePosition);
            const int nextSort = names.indexOf(next.sortKey);
            QVERIFY(nextSort >= 0);
            tree->sortByColumn(nextSort, next.direction);
            QCOMPARE(settings->get(key + "SortColumn").toString(), sortValue(next));
        }
        QCOMPARE(settings->get(legacyKey).toString(), legacy);
    }
}
