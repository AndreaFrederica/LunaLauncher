// SPDX-License-Identifier: GPL-3.0-only
#include <QAbstractItemView>
#include <QLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QTranslator>

#ifndef Q_MOC_RUN
namespace U02Fixture {
struct Screen {
    const char* key;
    const char* titleContext;
    const char* title;
    const char* formContext;
    const char* object;
    const char* source;
    const char* view;
    const char* icon;
};
constexpr Screen screens[] = {
    { "general", "LauncherPage", "General", "LauncherPage", "showNewsBarCheckBox", "Show News Bar", nullptr, "settings" },
    { "appearance", "AppearancePage", "Appearance", "AppearanceWidget", "enableCatCheckBox", "Enable cat", nullptr, "appearance" },
    { "tools", "ExternalToolsPage", "Tools", "ExternalToolsPage", "worldToolAddBtn", "&Add", nullptr, "externaltools" },
    { "mods", "ModFolderPage", "Mods", "ExternalResourcesPage", "actionAddItem", "&Add File", "treeView", "loadermods" },
    { "worlds", "WorldListPage", "Worlds", "WorldListPage", "actionAdd", "Add", "worldTreeView", "worlds" },
    { "screenshots", "ScreenshotsPage", "Screenshots", "ScreenshotsPage", "actionUpload", "Upload", "listView", "screenshots" }
};

// Deliberately distinct contexts: the page label and its Designer form need not
// live in the same translation unit. Do not translate unrelated Qt strings.
class Expanded final : public QTranslator {
   public:
    bool isEmpty() const override { return false; }
    QString translate(const char* context, const char* source, const char* = nullptr, int = -1) const override
    {
        for (const auto& s : screens) {
            if (!qstrcmp(context, s.titleContext) && !qstrcmp(source, s.title))
                return QStringLiteral("页面 · ") + QString::fromLatin1(source);
            if (!qstrcmp(context, s.formContext) && !qstrcmp(source, s.source))
                return QStringLiteral("扩展译文 · ") + QString::fromLatin1(source);
        }
        return {};
    }
};

struct IconScope {
    const QString previous = QIcon::themeName();
    const QString fallback = QIcon::fallbackThemeName();
    IconScope()
    {
        QIcon::setFallbackThemeName("pe_colored");
        QIcon::setThemeName("pe_colored");
    }
    ~IconScope()
    {
        QIcon::setFallbackThemeName(fallback);
        QIcon::setThemeName(previous);
    }
};

inline bool save(const QPixmap& pixmap, const QString& name)
{
    const auto root = qEnvironmentVariable("LUNA_U02_SNAPSHOTS");
    if (root.isEmpty()) return true;
    // ClassicTestApplication changes cwd to a disposable profile.
    if (!QDir::isAbsolutePath(root)) return false;
    const QDir dir(QDir(root).filePath(QStringLiteral("dpr-%1").arg(pixmap.devicePixelRatio(), 0, 'f', 3)));
    return QDir().mkpath(dir.absolutePath()) && pixmap.save(dir.filePath(name + ".png"), "PNG");
}

inline bool painted(const QImage& image)
{
    if (image.isNull()) return false;
    const auto first = image.pixel(0, 0);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (image.pixel(x, y) != first && qAlpha(image.pixel(x, y))) return true;
    return false;
}

inline QRect bounds(QWidget* child, QWidget* ancestor)
{
    return QRect(child->mapTo(ancestor, QPoint()), child->size());
}
} // namespace U02Fixture
#endif

void ClassicWorkflowTest::uiScalePages_data()
{
    QTest::addColumn<int>("screenIndex");
    QTest::addColumn<QSize>("requested");
    int index = 0;
    for (const auto& s : U02Fixture::screens) {
        QTest::addRow("%s-compact", s.key) << index << QSize(720, 540);
        QTest::addRow("%s-wide", s.key) << index << QSize(1080, 820);
        ++index;
    }
}

void ClassicWorkflowTest::uiScalePages()
{
    QFETCH(int, screenIndex);
    QFETCH(QSize, requested);
    const auto& s = U02Fixture::screens[screenIndex];
    U02Fixture::IconScope icons;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    MinecraftInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    std::unique_ptr<QWidget> page;
    switch (screenIndex) {
        case 0: page = std::make_unique<LauncherPage>(); break;
        case 1: page = std::make_unique<AppearancePage>(); break;
        case 2: page = std::make_unique<ExternalToolsPage>(); break;
        case 3: page = std::make_unique<ModFolderPage>(&instance, instance.loaderModList().get()); break;
        case 4: page = std::make_unique<WorldListPage>(&instance, instance.worldList().get()); break;
        case 5: {
            auto shots = std::make_unique<ScreenshotsPage>(root.filePath("shots"));
            QImage tile(160, 90, QImage::Format_RGB32);
            tile.fill(QColor(32, 128, 205));
            QVERIFY(tile.save(root.filePath(QStringLiteral("shots/测试 & landscape.png"))));
            shots->openedImpl();
            auto* list = shots->findChild<QListView*>("listView");
            QVERIFY(list && list->model());
            QTRY_COMPARE_WITH_TIMEOUT(list->model()->rowCount(list->rootIndex()), 1, 5000);
            page = std::move(shots);
            break;
        }
    }
    auto* base = dynamic_cast<BasePage*>(page.get());
    QVERIFY(base && page->layout());
    page->setAttribute(Qt::WA_DontShowOnScreen);
    page->resize(requested);
    page->show();
    QCoreApplication::processEvents();
    const auto dpr = page->devicePixelRatioF();
    QVERIFY(dpr > 0);
    if (qEnvironmentVariableIsSet("LUNA_U02_EXPECT_DPR")) {
        bool ok = false;
        const auto expected = qEnvironmentVariable("LUNA_U02_EXPECT_DPR").toDouble(&ok);
        QVERIFY2(ok && qAbs(dpr - expected) < 0.01, qPrintable(QStringLiteral("expected DPR %1; observed %2").arg(expected).arg(dpr)));
    }
    const auto icon = base->icon().pixmap(QSize(32, 32), dpr);
    QVERIFY2(U02Fixture::painted(icon.toImage()), s.icon);
    QCOMPARE(icon.toImage(), QIcon::fromTheme(s.icon).pixmap(QSize(32, 32), dpr).toImage());
    QVERIFY(qAbs(icon.width() - 32 * dpr) <= 1 && qAbs(icon.height() - 32 * dpr) <= 1);
    const auto tag = QString::fromLatin1(QTest::currentDataTag());
    QVERIFY(U02Fixture::save(icon, tag + "-icon"));
    auto* action = page->findChild<QAction*>(s.object);
    auto* control = page->findChild<QAbstractButton*>(s.object);
    QVERIFY(s.view ? action != nullptr : control != nullptr);
    const auto text = [&] { return action ? action->text() : control->text(); };
    const auto initialTitle = base->displayName();
    const auto initialText = text();
    QVERIFY(!initialTitle.isEmpty() && !initialText.isEmpty());

    const auto inspect = [&](const QString& language) {
        page->layout()->activate();
        QCoreApplication::processEvents();
        // Resource pages may have a separate scroll area for details, outside the toolbar.
        auto* scroll = control ? page->findChild<QScrollArea*>("scrollArea") : nullptr;
        if (scroll) {
            QVERIFY(control && scroll->widget() && scroll->widget()->isAncestorOf(control));
            scroll->verticalScrollBar()->setValue(0);
            scroll->horizontalScrollBar()->setValue(0);
            QVERIFY(U02Fixture::save(page->grab(), tag + "-" + language + "-top"));
            scroll->ensureWidgetVisible(control, 2, 2);
            QCoreApplication::processEvents();
        }
        const auto shot = page->grab();
        qInfo() << tag << language << "requested" << requested << "actual" << page->size()
                << "minimum" << page->minimumSizeHint() << "DPR" << dpr << "pixels" << shot.size();
        QVERIFY(U02Fixture::save(shot, tag + "-" + language));
        QCOMPARE(shot.devicePixelRatio(), dpr);
        QVERIFY(qAbs(shot.width() - page->width() * dpr) <= 1 && qAbs(shot.height() - page->height() * dpr) <= 1);
        QVERIFY(U02Fixture::painted(shot.toImage()));
        // A legitimate minimum can grow the compact page; the wide budget is a hard cap.
        QVERIFY(page->width() >= requested.width() && page->height() >= requested.height());
        QVERIFY(page->width() <= 1080 && page->height() <= 820);
        QAbstractButton* anchor = control;
        if (action) {
            auto* view = page->findChild<QAbstractItemView*>(s.view);
            auto* bar = page->findChild<WideBar*>();
            QVERIFY(view && view->isVisible() && bar && bar->isVisible());
            const auto viewRect = U02Fixture::bounds(view, page.get());
            const auto barRect = U02Fixture::bounds(bar, page.get());
            QVERIFY(page->rect().contains(viewRect) && page->rect().contains(barRect));
            QVERIFY(!viewRect.intersects(barRect));
            QVERIFY(view->viewport()->width() >= 160 && view->viewport()->height() >= 96);
            if (screenIndex == 5) {
                const auto row = view->model()->index(0, 0, view->rootIndex());
                QVERIFY(row.isValid());
                QTRY_VERIFY_WITH_TIMEOUT(!view->visualRect(row).isEmpty(), 2000);
                QVERIFY(view->viewport()->rect().contains(view->visualRect(row)));
            }
            QList<QRect> occupied;
            for (auto* button : bar->findChildren<QToolButton*>()) {
                if (!button->isVisible() || !button->inherits("ActionButton")) continue;
                const auto rect = U02Fixture::bounds(button, bar);
                QVERIFY2(!rect.isEmpty() && bar->rect().contains(rect), qPrintable(button->text()));
                for (const auto& other : occupied) QVERIFY2(!rect.intersects(other), qPrintable(button->text()));
                occupied.append(rect);
                // ExternalResourcesPage binds a default action (Qt can strip
                // accelerators), while Worlds and Screenshots mirror text.
                if (button->defaultAction() == action) {
                    QVERIFY(button->text() == action->iconText() || button->text() == action->text());
                    anchor = button;
                } else if (!button->defaultAction() && button->text() == action->text()) {
                    anchor = button;
                }
            }
            QVERIFY2(occupied.size() >= 2 && anchor, qPrintable(action->text()));
        }
        if (!action) {
            const char* peerName = screenIndex == 0 ? "showStatusBarCheckBox" : screenIndex == 1 ? "iconsComboBox" : "worldToolRemoveBtn";
            auto* peer = page->findChild<QWidget*>(peerName);
            QVERIFY2(peer && peer->isVisible() && !peer->size().isEmpty(), peerName);
            const auto peerRect = U02Fixture::bounds(peer, page.get());
            QVERIFY(!peerRect.intersects(U02Fixture::bounds(control, page.get())));
            if (!scroll) QVERIFY(page->rect().contains(peerRect));
        }
        QVERIFY(anchor && anchor->isVisible());
        const auto rect = U02Fixture::bounds(anchor, page.get());
        QVERIFY(page->rect().contains(rect));
        if (scroll) QVERIFY(scroll->viewport()->rect().contains(U02Fixture::bounds(anchor, scroll->viewport())));
        QVERIFY2(anchor->width() + 1 >= anchor->fontMetrics().size(Qt::TextShowMnemonic, anchor->text()).width(), qPrintable(anchor->text()));
        QVERIFY(anchor->height() >= anchor->fontMetrics().height());
        QVERIFY(U02Fixture::painted(anchor->grab().toImage()));
    };
    inspect("baseline");
    if (QTest::currentTestFailed()) return;
    U02Fixture::Expanded expanded;
    QTranslator catalog;
    const auto qm = qEnvironmentVariable("LUNA_U02_QM");
    if (!qm.isEmpty()) QVERIFY2(QDir::isAbsolutePath(qm) && catalog.load(qm), qPrintable(qm));
    QList<QTranslator*> translations{ &expanded };
    if (!qm.isEmpty()) translations.append(&catalog);
    for (auto* translator : translations) {
        const auto title = translator->translate(s.titleContext, s.title);
        const auto label = translator->translate(s.formContext, s.source);
        QVERIFY2(!title.isEmpty() && !label.isEmpty(), s.object);
        QVERIFY(QCoreApplication::installTranslator(translator));
        {
            const auto remove = qScopeGuard([&] { QCoreApplication::removeTranslator(translator); });
            base->retranslate();
            QCOMPARE(base->displayName(), title);
            QCOMPARE(text(), label);
            inspect(translator == &expanded ? "expanded" : "catalog");
            if (QTest::currentTestFailed()) return;
        }
        base->retranslate();
        QCOMPARE(base->displayName(), initialTitle);
        QCOMPARE(text(), initialText);
    }
}

void ClassicWorkflowTest::uiScaleIconThemes()
{
    U02Fixture::IconScope icons;
    QWidget probe;
    const auto dpr = probe.devicePixelRatioF();
    QList<QImage> rendered;
    for (const QString& theme : QStringList{ "pe_colored", "OSX", "iOS" }) {
        QIcon::setThemeName(theme);
        const auto pixmap = QIcon::fromTheme("minecraft").pixmap(QSize(48, 48), dpr);
        const auto image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QVERIFY2(U02Fixture::painted(image), qPrintable(theme));
        QVERIFY(qAbs(image.width() - 48 * dpr) <= 1 && qAbs(image.height() - 48 * dpr) <= 1);
        QVERIFY(U02Fixture::save(pixmap, "minecraft-" + theme));
        QVERIFY2(!rendered.contains(image), qPrintable(theme));
        rendered.append(image);
    }
    QIcon::setThemeName("pe_colored");
    QCOMPARE(QIcon::fromTheme("minecraft").pixmap(QSize(48, 48), dpr).toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied),
             rendered.first());
}
