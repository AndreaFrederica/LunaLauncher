// SPDX-License-Identifier: GPL-3.0-only
#include <QComboBox>
#include <QItemSelectionModel>
#include <QListView>
#include <QPushButton>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include "Application.h"
#include "ResourceDownloadTask.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/mod/ModFolderModel.h"
#include "settings/INISettingsObject.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/ResourceDownloadDialog.h"
#include "ui/pages/modplatform/ModModel.h"
#include "ui/pages/modplatform/ResourcePage.h"

void ClassicWorkflowTest::channelSelection_data()
{
    QTest::addColumn<QString>("preference");
    QTest::addColumn<bool>("hideReleases");
    QTest::addColumn<int>("preferredSource");
    QTest::addColumn<int>("manualSource");
    QTest::newRow("release-manual-beta") << QStringLiteral(R"(["ReLeAsE"])") << false << 4 << 3;
    QTest::newRow("first-allowed-not-channel-order") << QStringLiteral(R"(["release","beta"])") << false << 3 << 1;
    QTest::newRow("unrestricted-manual-older-release") << QStringLiteral("[]") << false << 1 << 5;
    QTest::newRow("no-preferred-visible") << QStringLiteral(R"(["release"])") << true << 1 << 3;
}

void ClassicWorkflowTest::channelSelection()
{
    QFETCH(QString, preference);
    QFETCH(bool, hideReleases);
    QFETCH(int, preferredSource);
    QFETCH(int, manualSource);
    using Pack = ModPlatform::IndexedPack;
    using Channel = ModPlatform::IndexedVersionType;
    using PageBase = ResourceDownload::ResourcePage;
    using DialogBase = ResourceDownload::ResourceDownloadDialog;

    // Seed the search results only. Keep ModModel's loader, Minecraft and explicit
    // release filters, and ResourcePage's two independent selection paths.
    struct Results final : ResourceDownload::ModModel {
        Results(BaseInstance& instance, const QList<Pack::Ptr>& packs, bool hideStable)
            : ModModel(instance, nullptr, "P05", "P05", false)
        {
            auto filter = std::make_shared<ModFilterWidget::Filter>();
            filter->loaders = ModPlatform::Fabric;
            filter->versions = { Version("1.21.1") };
            filter->side = ModPlatform::Side::NoSide;
            if (hideStable) filter->releases = { Channel::Alpha, Channel::Beta };
            setFilter(filter);
            m_packs = packs;
        }
        QVariant data(const QModelIndex& index, int role) const override
        {
            // Never fetch remote icons or translated project titles in this fixture.
            if (role == Qt::DecorationRole) return {};
            return ResourceDownload::ResourceModel::data(index, role);
        }
    };
    struct Browser final : PageBase {
        Browser(DialogBase* parent, BaseInstance& instance, Results* results) : PageBase(parent, instance) { m_model = results; }
        QString id() const override { return "p05"; }
        QString displayName() const override { return id(); }
        QString debugName() const override { return id(); }
        QString metaEntryBase() const override { return id(); }
        QString helpPage() const override { return {}; }
        QIcon icon() const override { return {}; }
        bool shouldDisplay() const override { return true; }
        bool supportsFiltering() const override { return false; }
        QMap<QString, QString> urlHandlers() const override { return {}; }
        void triggerSearch() override {}  // All packs and their versions are already loaded.
        void bind(QListView* view, QComboBox* box, QPushButton* button)
        {
            view->setModel(m_model);
            connect(view->selectionModel(), &QItemSelectionModel::currentChanged, this, &Browser::onSelectionChanged);
            connect(box, &QComboBox::currentIndexChanged, this, &Browser::onVersionSelectionChanged);
            connect(button, &QPushButton::clicked, this, &Browser::onResourceSelected);
        }
    };
    struct Dialog final : DialogBase {
        using DialogBase::DialogBase;
        Browser* page = nullptr;
        QList<BasePage*> getPages() override { return { page }; }
    };

    const auto makePack = [](const QString& name) {
        auto pack = std::make_shared<Pack>();
        pack->provider = ModPlatform::ResourceProvider::MODRINTH;
        pack->addonId = name;
        pack->slug = pack->name = name;
        pack->versionsLoaded = pack->extraDataLoaded = true;
        const auto append = [&](Channel type, ModPlatform::ModLoaderType loader, const QString& game) {
            ModPlatform::IndexedVersion v;
            v.addonId = name;
            v.fileId = name + QString::number(pack->versions.size());
            v.version = v.version_number = v.fileId.toString();
            v.version_type = type;
            v.loaders = loader;
            v.mcVersion = QStringList{ game };
            v.fileName = v.version + ".jar";
            v.downloadUrl = "https://example.invalid/" + v.fileName;
            pack->versions.append(v);
        };
        append(Channel::Release, ModPlatform::Forge, "1.21.1");   // 0: wrong loader
        append(Channel::Alpha, ModPlatform::Fabric, "1.21.1");    // 1: first visible
        append(Channel::Release, ModPlatform::Fabric, "1.20.1");  // 2: wrong game
        append(Channel::Beta, ModPlatform::Fabric, "1.21.1");
        append(Channel::Release, ModPlatform::Fabric, "1.21.1");
        append(Channel::Release, ModPlatform::Fabric, "1.21.1");
        return pack;
    };
    const auto current = makePack("current");
    const auto other = makePack("other");
    const auto incompatible = makePack("incompatible");
    incompatible->versions.resize(1);

    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto* settings = APPLICATION->settings();
    const auto saved = settings->get("ModUpdateReleaseTypes");
    const auto restore = qScopeGuard([&] { settings->set("ModUpdateReleaseTypes", saved); });
    settings->set("ModUpdateReleaseTypes", preference);
    MinecraftInstance instance(settings, std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    const auto mods = instance.loaderModList();
    QWidget parent;
    Dialog dialog(&parent, mods.get());
    auto* results = new Results(instance, { current, other, incompatible }, hideReleases);
    auto* page = new Browser(&dialog, instance, results);
    dialog.page = page;
    auto* view = page->findChild<QListView*>("packView");
    auto* box = page->findChild<QComboBox*>("versionSelectionBox");
    auto* button = page->findChild<QPushButton*>("resourceSelectionButton");
    QVERIFY(view && box && button);
    page->bind(view, box, button);
    dialog.initializeContainer();
    QVERIFY(dialog.selectedPage() == page);
    view->setCurrentIndex(results->index(0, 0));
    QVERIFY(page->getCurrentPack() == current);
    const QList<int> visible = hideReleases ? QList<int>{ 1, 3 } : QList<int>{ 1, 3, 4, 5 };
    QCOMPARE(box->count(), int(visible.size()));
    for (int row = 0; row < box->count(); ++row) {
        const auto source = visible.at(row);
        QCOMPARE(box->itemData(row).toInt(), source);
        QVERIFY(box->itemText(row).contains(current->versions.at(source).version));
    }
    QCOMPARE(box->currentData().toInt(), preferredSource);
    QVERIFY(button->isEnabled());
    QVERIFY(dialog.getTasks().isEmpty());
    QVERIFY(!current->isAnyVersionSelected());

    // Add the default, then replace it via the actual combo and selection button.
    button->click();
    QCOMPARE(dialog.getTasks().size(), 1);
    QCOMPARE(dialog.getTasks().first()->getVersionID(), current->versions.at(preferredSource).fileId);
    const int manualRow = box->findData(manualSource);
    QVERIFY(manualRow >= 0);
    box->setCurrentIndex(manualRow);
    QCOMPARE(box->currentData().toInt(), manualSource);
    QCOMPARE(dialog.getTasks().size(), 1);
    QCOMPARE(dialog.getTasks().first()->getVersionID(), current->versions.at(preferredSource).fileId);
    button->click();
    QCOMPARE(dialog.getTasks().size(), 1);
    QCOMPARE(dialog.getTasks().first()->getVersionID(), current->versions.at(manualSource).fileId);
    QVERIFY(current->isVersionSelected(manualSource));
    QVERIFY(!current->isVersionSelected(preferredSource));

    // Toggle a different row without moving the current index: it must use its
    // own default, never the manual index from the visible combo.
    view->doubleClicked(results->index(1, 0));
    QCOMPARE(view->currentIndex().row(), 0);
    QCOMPARE(box->currentData().toInt(), manualSource);
    QCOMPARE(dialog.getTasks().size(), 2);
    QVERIFY(other->isVersionSelected(preferredSource));
    QVERIFY(!other->isVersionSelected(manualSource));
    QCOMPARE(dialog.getTasks().last()->getVersionID(), other->versions.at(preferredSource).fileId);
    view->doubleClicked(results->index(1, 0));
    QCOMPARE(dialog.getTasks().size(), 1);
    QVERIFY(!other->isAnyVersionSelected());

    // Return goes through the page event filter, not the selection button.
    QTest::keyClick(view, Qt::Key_Return);
    QVERIFY(dialog.getTasks().isEmpty());
    QTest::keyClick(view, Qt::Key_Return);
    QCOMPARE(dialog.getTasks().size(), 1);
    QCOMPARE(dialog.getTasks().first()->getVersionID(), current->versions.at(manualSource).fileId);

    view->setCurrentIndex(results->index(2, 0));
    QCOMPARE(box->count(), 1);
    QCOMPARE(box->currentData().toInt(), -1);
    QVERIFY(!button->isEnabled());
    button->click();
    QCOMPARE(dialog.getTasks().size(), 1);
    QVERIFY(!incompatible->isAnyVersionSelected());
    QCOMPARE(settings->get("ModUpdateReleaseTypes").toString(), preference);
}
