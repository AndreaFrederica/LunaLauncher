// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::wideBarLegacyVisibilityAndSharedActions()
{
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const auto path = profile.filePath("widebar.ini");
    const QString key = QStringLiteral("WideBarVisibility_instanceToolBar");
    // Independent cb2a6215d fixture: bits + comma + Base64(SHA1(concatenated Latin-1 labels)).
    const auto suffix = QByteArray(",") + QCryptographicHash::hash("OpenEdit", QCryptographicHash::Sha1).toBase64();
    const auto legacy = QByteArray("01") + suffix;
    {
        QSettings old(path, QSettings::IniFormat);
        old.setValue("ConfigVersion", "1.2");
        old.setValue(key, legacy);
        old.sync();
        QCOMPARE(old.status(), QSettings::NoError);
    }

    QObject owner;
    QPointer<QAction> shared = new QAction("Lock toolbars", &owner);
    QSignalSpy triggered(shared.data(), &QAction::triggered);
    QAction open("Open", &owner), edit("Edit", &owner);
    {
        INISettingsObject settings(path);
        settings.registerSetting(key, QString());
        QCOMPARE(settings.get(key).toString().toLatin1(), legacy.toBase64());
        WideBar bar;
        bar.addAction(&open);
        bar.addSeparator();
        bar.addAction(&edit);
        bar.addContextMenuAction(shared.data());
        bar.show();
        auto* first = bar.actions().first();
        auto* last = bar.actions().last();
        auto* button = qobject_cast<QToolButton*>(bar.widgetForAction(first));
        QVERIFY(button);
        auto popup = [&bar, &shared]() -> QMenu* {
            bar.showVisibilityMenu(QPoint(1, 1));
            const auto menus = bar.findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
            for (auto* menu : menus) {
                if (menu->actions().contains(shared.data())) {
                    menu->hide();
                    return menu;
                }
            }
            return nullptr;
        };
        auto* menu = popup();
        QVERIFY(menu);
        QCOMPARE(menu->actions().size(), 4);
        QCOMPARE(menu->actions().first(), shared.data());
        QVERIFY(menu->actions().at(1)->isSeparator());
        QPointer<QAction> originalToggle = menu->actions().at(2);
        QVERIFY(originalToggle->isChecked());
        bar.setVisibilityState(QByteArray::fromBase64(settings.get(key).toString().toLatin1()));
        QCOMPARE(bar.getVisibilityState(), legacy);
        QVERIFY(!first->isVisible() && last->isVisible() && open.isVisible());
        QCOMPARE(popup(), menu);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(originalToggle.isNull());
        QVERIFY(shared && shared->parent() == &owner);
        QCOMPARE(menu->actions().size(), 4);
        QCOMPARE(menu->actions().first(), shared.data());
        auto* showOpen = menu->actions().at(2);
        QVERIFY(showOpen->isCheckable() && !showOpen->isChecked());
        QCOMPARE(showOpen->text(), open.text());
        open.setEnabled(false);
        showOpen->trigger();
        QVERIFY(first->isVisible() && !button->isEnabled());
        open.setEnabled(true);
        QVERIFY(button->isEnabled());
        menu->actions().last()->trigger();
        QCOMPARE(bar.getVisibilityState(), QByteArray("10") + suffix);
        QVERIFY(settings.set(key, QString::fromLatin1(bar.getVisibilityState().toBase64())));

        // A late shared action must invalidate even a previously clean menu.
        auto* late = new QAction("Status bar", &owner);
        bar.addContextMenuAction(late);
        QCOMPARE(popup(), menu);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(shared);
        QCOMPARE(menu->actions().size(), 5);
        QCOMPARE(menu->actions().at(1), late);
        QVERIFY(!menu->actions().last()->isChecked());
        QPointer<QAction> removedToggle = menu->actions().last();
        bar.removeAction(&edit);
        QCOMPARE(popup(), menu);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(shared && removedToggle.isNull());
        QCOMPARE(menu->actions().size(), 4);
        QCOMPARE(menu->actions().last()->text(), open.text());
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(shared);
    shared->trigger();
    QCOMPARE(triggered.count(), 1);

    INISettingsObject reopened(path);
    reopened.registerSetting(key, QString());
    const auto saved = QByteArray::fromBase64(reopened.get(key).toString().toLatin1());
    QCOMPARE(saved, QByteArray("10") + suffix);
    WideBar restored;
    restored.addAction(&open);
    restored.insertSpacer(&open);
    restored.addAction(&edit);
    restored.setVisibilityState(QByteArray(saved));
    QCOMPARE(restored.getVisibilityState(), saved);
    WideBar reordered;
    reordered.addAction(&edit);
    reordered.addAction(&open);
    const auto unchanged = reordered.getVisibilityState();
    reordered.setVisibilityState(QByteArray(saved));
    QCOMPARE(reordered.getVisibilityState(), unchanged);
    QVERIFY(unchanged.startsWith("11,"));
}

void ClassicWorkflowTest::wideBarInsertionRemovalAndWidths()
{
    QAction first("A"), last("B"), missing("Missing");
    QPointer<QAction> wide = new QAction("A deliberately much wider toolbar action", &first);
    QMenu dropdown;
    WideBar bar("Instance");
    bar.setOrientation(Qt::Vertical);
    bar.addAction(&first);
    bar.insertActionAfter(&first, &last);
    QCOMPARE(bar.actions().size(), 2);
    auto* a = bar.actions().first();
    auto* b = bar.actions().last();
    auto* left = qobject_cast<QToolButton*>(bar.widgetForAction(a));
    auto* right = qobject_cast<QToolButton*>(bar.widgetForAction(b));
    QVERIFY(left && right);
    first.setMenu(&dropdown);
    first.setText("Open");
    QCOMPARE(left->menu(), &dropdown);
    QCOMPARE(left->popupMode(), QToolButton::MenuButtonPopup);
    first.setMenu(nullptr);
    first.setText("A");
    QVERIFY(!left->menu());
    QCOMPARE(left->popupMode(), QToolButton::DelayedPopup);
    QSignalSpy clicked(&first, &QAction::triggered);
    left->click();
    QCOMPARE(clicked.count(), 1);

    QWidget orphan;
    QVERIFY(!bar.insertWidgetBefore(&missing, &orphan));
    QVERIFY(!orphan.parent());
    QVERIFY(!bar.insertSeparator(nullptr));
    auto* separator = bar.insertSeparator(&last);
    QVERIFY(separator && separator->isSeparator());
    auto* panel = new QWidget(&bar);
    auto* nested = new QToolButton(panel);
    nested->setFixedWidth(37);
    auto* inserted = bar.insertWidgetBefore(separator, panel);
    QVERIFY(inserted && bar.widgetForAction(inserted) == panel);
    QCOMPARE(bar.actions(), (QList<QAction*>{ a, inserted, separator, b }));
    bar.show();
    bar.setUniformWidths(true);
    const int initial = left->minimumWidth();
    QVERIFY(initial > 0);
    QCOMPARE(left->maximumWidth(), initial);
    QCOMPARE(right->minimumWidth(), initial);
    QCOMPARE(right->maximumWidth(), initial);
    bar.insertActionBefore(inserted, wide.data());
    QCOMPARE(bar.actions().size(), 5);
    QPointer<QAction> wrapper = bar.actions().at(1);
    QPointer<QToolButton> longest = qobject_cast<QToolButton*>(bar.widgetForAction(wrapper.data()));
    QVERIFY(longest && longest->text() == wide->text());
    QVERIFY(left->minimumWidth() > initial);
    QCOMPARE(longest->maximumWidth(), left->minimumWidth());
    QCOMPARE(right->minimumWidth(), left->minimumWidth());
    QCOMPARE(nested->minimumWidth(), 37);
    {
        std::unique_ptr<QMenu> context(bar.createContextMenu());
        const auto items = context->actions();
        QCOMPARE(items.size(), 4);
        QCOMPARE(items.at(0), &first);
        QCOMPARE(items.at(1), wide.data());
        QVERIFY(items.at(2)->isSeparator());
        QCOMPARE(items.at(3), &last);
    }
    bar.removeAction(wide.data());
    QCOMPARE(bar.actions(), (QList<QAction*>{ a, inserted, separator, b }));
    QCOMPARE(left->minimumWidth(), initial);
    QCOMPARE(right->maximumWidth(), initial);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(wrapper.isNull() && longest.isNull());
    QVERIFY(wide);
    QSignalSpy stillOwned(wide.data(), &QAction::triggered);
    wide->trigger();
    QCOMPARE(stillOwned.count(), 1);
    bar.removeAction(inserted);
    bar.removeAction(separator);
    bar.removeAction(&missing);
    QCOMPARE(bar.actions(), (QList<QAction*>{ a, b }));
    bar.setUniformWidths(false);
    for (auto* button : { left, right }) {
        QCOMPARE(button->minimumWidth(), 0);
        QCOMPARE(button->maximumWidth(), QWIDGETSIZE_MAX);
    }
    bar.removeAction(b);
    QCOMPARE(bar.actions(), QList<QAction*>{ a });
    std::unique_ptr<QMenu> remaining(bar.createContextMenu());
    QCOMPARE(remaining->actions(), QList<QAction*>{ &first });
}
