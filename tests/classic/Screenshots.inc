// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::screenshotsSelectionAndRename()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString folder = root.filePath(QStringLiteral("截图 & captures"));
    ScreenshotsPage page(folder);
    QVERIFY(QFileInfo(folder).isDir());
    const QDir dir(folder);
    QImage image(80, 40, QImage::Format_RGB32);
    image.fill(Qt::red);
    const auto older = dir.filePath("older.png");
    QVERIFY(image.save(older));
    QFile old(older);
    QVERIFY(old.open(QIODevice::ReadWrite));
    QVERIFY(old.setFileTime(QDateTime::currentDateTimeUtc().addDays(-1), QFileDevice::FileModificationTime));
    old.close();
    image.fill(Qt::blue);
    QVERIFY(image.save(dir.filePath("new.v2.PNG"), "PNG"));
    QVERIFY(image.save(dir.filePath("ignored.jpg"), "PNG"));
    QVERIFY(dir.mkdir("subdir.png"));
    page.openedImpl();
    auto* list = page.findChild<QListView*>("listView");
    auto* upload = page.findChild<QAction*>("actionUpload");
    auto* copy = page.findChild<QAction*>("actionCopy_Image");
    auto* files = page.findChild<QAction*>("actionCopy_File_s");
    auto* remove = page.findChild<QAction*>("actionDelete");
    auto* rename = page.findChild<QAction*>("actionRename");
    auto* folderAction = page.findChild<QAction*>("actionView_Folder");
    QVERIFY(list && list->selectionModel() && upload && copy && files && remove && rename && folderAction);
    QCOMPARE(list->selectionMode(), QAbstractItemView::ExtendedSelection);
    auto* proxy = qobject_cast<QIdentityProxyModel*>(list->model());
    QVERIFY(proxy);
    auto* source = qobject_cast<QFileSystemModel*>(proxy->sourceModel());
    QVERIFY(source && !source->isReadOnly());
    const auto row = [&](int i) { return proxy->index(i, 0, list->rootIndex()); };
    QTRY_COMPARE(proxy->rowCount(list->rootIndex()), 2);
    QTRY_COMPARE(row(0).data().toString(), QStringLiteral("new.v2"));
    QCOMPARE(row(0).data(Qt::EditRole).toString(), QStringLiteral("new.v2"));
    QCOMPARE(row(1).data().toString(), QStringLiteral("older"));
    QCOMPARE(source->fileInfo(proxy->mapToSource(row(1))).canonicalFilePath(), QFileInfo(older).canonicalFilePath());
    QMimeData local;
    local.setUrls({ QUrl::fromLocalFile(older) });
    QVERIFY(!source->canDropMimeData(&local, Qt::CopyAction, -1, -1, proxy->mapToSource(list->rootIndex())));
    const auto state = [&](int count) {
        return upload->isEnabled() == (count > 0) && copy->isEnabled() == (count == 1) && files->isEnabled() == (count > 0)
               && remove->isEnabled() == (count > 0) && rename->isEnabled() == (count == 1) && folderAction->isEnabled();
    };
    auto* selection = list->selectionModel();
    selection->clearSelection();
    QVERIFY(state(0));
    selection->setCurrentIndex(row(0), QItemSelectionModel::ClearAndSelect);
    QVERIFY(state(1));
    selection->select(row(1), QItemSelectionModel::Select);
    QVERIFY(state(2));
    QTest::keyClick(list, Qt::Key_F2);
    QVERIFY(!list->findChild<QLineEdit*>());

    // Inspect the actual blocking context menu, not just the toolbar's list of actions.
    const auto contextHasImage = [&] {
        bool found = false;
        bool hasImage = false;
        QTimer timer;
        connect(&timer, &QTimer::timeout, &page, [&] {
            for (auto* menu : page.findChildren<QMenu*>()) {
                if (!menu->isVisible())
                    continue;
                found = menu->actions().contains(files) && menu->actions().contains(remove);
                hasImage = menu->actions().contains(copy);
                menu->close();
            }
        });
        timer.start(20);
        list->customContextMenuRequested(QPoint(5, 5));
        return found ? int(hasImage) : -1;
    };
    QCOMPARE(contextHasImage(), 0);
    // Deselecting produces an empty selection delta, but one file remains selected.
    selection->select(row(0), QItemSelectionModel::Deselect);
    QVERIFY(state(1));
    QCOMPARE(contextHasImage(), 1);
    selection->setCurrentIndex(row(0), QItemSelectionModel::NoUpdate);
    QCOMPARE(selection->currentIndex(), row(0));
    QTest::keyClick(list, Qt::Key_F2);
    QTRY_VERIFY(list->findChild<QLineEdit*>());
    auto* edit = list->findChild<QLineEdit*>();
    QCOMPARE(edit->text(), QStringLiteral("older"));
    const QString name = QStringLiteral("改名 #1.v3");
    edit->setText(name);
    QTest::keyClick(edit, Qt::Key_Return);
    const auto renamed = dir.filePath(name + ".png");
    QTRY_VERIFY(QFileInfo::exists(renamed));
    QVERIFY(!QFileInfo::exists(older));
    QCOMPARE(QImage(renamed).pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(QImage(dir.filePath("new.v2.PNG")).pixelColor(0, 0), QColor(Qt::blue));
    QTRY_VERIFY(row(0).data().toString() == name || row(1).data().toString() == name);
    selection->clearSelection();
    QVERIFY(state(0));
}

void ClassicWorkflowTest::screenshotsClipboard()
{
    // Native clipboard contents may be lazy or private. Never read or replace them on a desktop.
    if (QApplication::platformName() != "offscreen" && QApplication::platformName() != "minimal")
        QSKIP("Use QT_QPA_PLATFORM=offscreen for the isolated clipboard test");
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto a = root.filePath(QStringLiteral("A 是 #1%.png"));
    const auto b = root.filePath("B & two.png");
    QImage image(47, 29, QImage::Format_RGB32);
    image.fill(Qt::magenta);
    QVERIFY(image.save(a));
    image.fill(Qt::cyan);
    QVERIFY(image.save(b));
    QFile broken(root.filePath("broken.png"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    QCOMPARE(broken.write("bad"), 3);
    broken.close();
    ScreenshotsPage page(root.path());
    page.openedImpl();
    auto* list = page.findChild<QListView*>("listView");
    auto* copy = page.findChild<QAction*>("actionCopy_Image");
    auto* files = page.findChild<QAction*>("actionCopy_File_s");
    QVERIFY(list && list->selectionModel() && copy && files);
    const auto indexFor = [&](const QString& path) {
        for (int i = 0; i < list->model()->rowCount(list->rootIndex()); ++i) {
            const auto idx = list->model()->index(i, 0, list->rootIndex());
            if (idx.data(QFileSystemModel::FilePathRole).toString() == path)
                return idx;
        }
        return QModelIndex{};
    };
    QTRY_VERIFY(indexFor(a).isValid() && indexFor(b).isValid() && indexFor(broken.fileName()).isValid());
    auto* clipboard = QApplication::clipboard();
    const auto clear = qScopeGuard([&] { clipboard->clear(); });
    auto* selection = list->selectionModel();
    selection->setCurrentIndex(indexFor(b), QItemSelectionModel::ClearAndSelect);
    selection->select(indexFor(a), QItemSelectionModel::ClearAndSelect);
    copy->trigger();
    QCOMPARE(clipboard->image().size(), image.size());
    QCOMPARE(clipboard->image().pixelColor(0, 0), QColor(Qt::magenta));
    files->trigger();
    QVERIFY(clipboard->mimeData());
    QCOMPARE(clipboard->mimeData()->urls(), QList<QUrl>{ QUrl::fromLocalFile(a) });
    selection->select(indexFor(b), QItemSelectionModel::Select);
    QTest::keySequence(list, QKeySequence(QKeySequence::Copy));
    QVERIFY(clipboard->mimeData());
    const auto urls = clipboard->mimeData()->urls();
    QCOMPARE(urls.size(), 2);
    QVERIFY(urls.contains(QUrl::fromLocalFile(a)) && urls.contains(QUrl::fromLocalFile(b)));
    QVERIFY(QMetaObject::invokeMethod(&page, "on_actionCopy_Image_triggered", Qt::DirectConnection));
    QVERIFY(clipboard->mimeData());
    QCOMPARE(clipboard->mimeData()->urls(), urls);
    clipboard->setText("unchanged");
    selection->clearSelection();
    QTest::keySequence(list, QKeySequence(QKeySequence::Copy));
    QCOMPARE(clipboard->text(), QStringLiteral("unchanged"));
    selection->select(indexFor(broken.fileName()), QItemSelectionModel::ClearAndSelect);
    QVERIFY(copy->isEnabled());
    copy->trigger();
    QCOMPARE(clipboard->text(), QStringLiteral("unchanged"));
}

void ClassicWorkflowTest::screenshotsConfirmationsAndDelete()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QImage image(32, 16, QImage::Format_RGB32);
    image.fill(Qt::green);
    for (const auto& name : QStringList{ "one.png", "two.png", "keep.png" })
        QVERIFY(image.save(root.filePath(name)));
    const bool previous = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restore = qScopeGuard([&] { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous); });
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    ScreenshotsPage page(root.path());
    page.openedImpl();
    auto* list = page.findChild<QListView*>("listView");
    auto* upload = page.findChild<QAction*>("actionUpload");
    auto* remove = page.findChild<QAction*>("actionDelete");
    QVERIFY(list && list->selectionModel() && upload && remove);
    const auto find = [&](const QString& name) {
        for (int i = 0; i < list->model()->rowCount(list->rootIndex()); ++i) {
            const auto idx = list->model()->index(i, 0, list->rootIndex());
            if (idx.data().toString() == name)
                return idx;
        }
        return QModelIndex{};
    };
    QTRY_VERIFY(find("one").isValid() && find("two").isValid() && find("keep").isValid());
    auto* selection = list->selectionModel();
    int prompts = 0;
    bool validPrompt = true;
    bool approveDeletion = false;
    QString text;
    QTimer responder;
    connect(&responder, &QTimer::timeout, &page, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box)
            return;
        ++prompts;
        text = box->text();
        validPrompt &= box->icon() == QMessageBox::Warning && box->defaultButton() && box->defaultButton() == box->button(QMessageBox::No)
                       && box->button(QMessageBox::Yes) && box->button(QMessageBox::No);
        if (!validPrompt) {
            box->reject();
            return;
        }
        if (approveDeletion) {
            // Only the final Delete call can reach this branch. Change selection while exec() is nested.
            approveDeletion = false;
            selection->setCurrentIndex(find("keep"), QItemSelectionModel::ClearAndSelect);
            box->button(QMessageBox::Yes)->click();
        } else {
            box->button(QMessageBox::No)->click();
        }
    });
    responder.start(20);
    selection->clearSelection();
    QTest::keyClick(list, Qt::Key_Delete);
    QCOMPARE(prompts, 0);
    selection->setCurrentIndex(find("one"), QItemSelectionModel::ClearAndSelect);
    upload->trigger(); // No upload is ever accepted.
    QCOMPARE(prompts, 1);
    QVERIFY(validPrompt && page.apply());
    const QString single = text;
    selection->select(find("two"), QItemSelectionModel::Select);
    upload->trigger();
    QCOMPARE(prompts, 2);
    QVERIFY(validPrompt && page.apply());
    QVERIFY(text != single && text.contains('2'));
    QTest::keyClick(list, Qt::Key_Delete);
    QCOMPARE(prompts, 3);
    QVERIFY(validPrompt && text.contains('2'));
    QVERIFY(QFileInfo::exists(root.filePath("one.png")) && QFileInfo::exists(root.filePath("two.png")));
    QCOMPARE(selection->selectedIndexes().size(), 2);
    approveDeletion = true;
    remove->trigger();
    QCOMPARE(prompts, 4);
    QVERIFY(validPrompt && !approveDeletion);
    QVERIFY(!QFileInfo::exists(root.filePath("one.png")) && !QFileInfo::exists(root.filePath("two.png")));
    QCOMPARE(QImage(root.filePath("keep.png")).pixelColor(0, 0), QColor(Qt::green));
    QTRY_COMPARE(list->model()->rowCount(list->rootIndex()), 1);
    QVERIFY(find("keep").isValid());
}

void ClassicWorkflowTest::screenshotsThumbnailRefresh()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const auto path = root.filePath("preview.png");
    const auto save = [&](QSize size, Qt::GlobalColor color) {
        QImage image(size, QImage::Format_RGB32);
        image.fill(color);
        return image.save(path);
    };
    QVERIFY(save(QSize(640, 320), Qt::red));
    std::atomic_int updates{ 0 };
    std::atomic_bool wrongThread{ false };
    ScreenshotsPage page(root.path());
    page.openedImpl();
    auto* list = page.findChild<QListView*>("listView");
    QVERIFY(list && list->model());
    auto* model = list->model();
    const auto index = [&] { return model->index(0, 0, list->rootIndex()); };
    auto* gui = QApplication::instance()->thread();
    connect(model, &QAbstractItemModel::dataChanged, &page,
            [&, gui](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
                if (roles.contains(Qt::DecorationRole) && first == last) {
                    if (QThread::currentThread() != gui)
                        wrongThread.store(true);
                    ++updates;
                }
            }, Qt::DirectConnection);
    QTRY_VERIFY(index().isValid());
    const auto thumbnail = [&] {
        const auto icon = qvariant_cast<QIcon>(index().data(Qt::DecorationRole));
        return icon.pixmap(QSize(256, 256), 1.0).toImage();
    };
    const auto matches = [&](Qt::GlobalColor color, bool landscape) {
        const auto small = thumbnail();
        return small.size() == QSize(256, 256) && small.pixelColor(128, 128) == QColor(color)
               && small.pixelColor(16, 128).alpha() == (landscape ? 255 : 0)
               && small.pixelColor(128, 16).alpha() == (landscape ? 0 : 255);
    };
    QTRY_VERIFY_WITH_TIMEOUT(matches(Qt::red, true), 10000);
    QVERIFY(updates.load() > 0);
    const int before = updates.load();
    QVERIFY(save(QSize(320, 640), Qt::blue));
    QTRY_VERIFY_WITH_TIMEOUT(matches(Qt::blue, false), 10000);
    QVERIFY(updates.load() > before);
    const int replaced = updates.load();
    QFile bad(path);
    QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(bad.write("invalid PNG"), 11);
    bad.close();
    QTRY_VERIFY_WITH_TIMEOUT(updates.load() > replaced && !matches(Qt::blue, false), 10000);
    QVERIFY(save(QSize(640, 320), Qt::green));
    QTRY_VERIFY_WITH_TIMEOUT(matches(Qt::green, true), 10000);
    QVERIFY(!wrongThread.load());
}

void ClassicWorkflowTest::screenshotsToolbarReopen()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto* settings = APPLICATION->settings();
    const QString key = QStringLiteral("WideBarVisibility_screenshots");
    settings->getOrRegisterSetting(key);
    const QVariant previous = settings->get(key);
    const auto restore = qScopeGuard([&] {
        if (previous.isValid())
            settings->set(key, previous);
        else
            settings->reset(key);
    });
    settings->reset(key);
    QByteArray custom;
    {
        ScreenshotsPage page(root.path());
        page.closedImpl(); // No setting has been attached yet.
        page.openedImpl();
        auto* bar = page.findChild<WideBar*>("toolBar");
        QVERIFY(bar);
        custom = bar->getVisibilityState();
        QCOMPARE(custom.indexOf(','), 6);
        custom[0] = '0';
        custom[3] = '0';
        bar->setVisibilityState(QByteArray(custom));
        QCOMPARE(bar->getVisibilityState(), custom);
        page.closedImpl();
        QCOMPARE(QByteArray::fromBase64(settings->get(key).toByteArray()), custom);
    }
    ScreenshotsPage reopened(root.path());
    reopened.openedImpl();
    auto* bar = reopened.findChild<WideBar*>("toolBar");
    QVERIFY(bar);
    QCOMPARE(bar->getVisibilityState(), custom);
    reopened.closedImpl();
    reopened.openedImpl();
    QCOMPARE(bar->getVisibilityState(), custom);
    reopened.closedImpl();
}
