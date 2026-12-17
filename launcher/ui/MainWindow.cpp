// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Authors: Andrew Okin
 *               Peterix
 *               Orochimarufan <orochimarufan.x3@gmail.com>
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "Application.h"
#include "BuildConfig.h"
#include "FileSystem.h"

#include "api/LauncherApi.h"
#include "api/LauncherApiDomains.h"
#include "api/LauncherApiInstances.h"
#include "cli/UserInteraction.h"
#include "InstanceImportTask.h"
#include <QInputDialog>
#include "MainWindow.h"
#include "ClassicInstanceAccess.h"
#include "api/LauncherApiCore.h"
#include "api/LauncherApiObjects.h"
#include "minecraft/online/Terracotta.h"
#include "minecraft/online/YukariConnect.h"
#include "ui_MainWindow.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QVariant>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMainWindow>
#include <algorithm>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>
#include <QWidgetAction>
#include <QTemporaryDir>
#include "settings/INISettingsObject.h"
#include <memory>

#include <BaseInstance.h>
#include <BuildConfig.h>
#include <DesktopServices.h>
#include <InstanceList.h>
#include "InstanceStore.h"
#include "VanillaConversion.h"
#include "VanillaConversionTask.h"
#include <MMCZip.h>
#include <icons/IconList.h>
#include <java/JavaInstallList.h>
#include <java/JavaUtils.h>
#include <launch/LaunchTask.h>
#include <minecraft/MinecraftInstance.h>
#include <minecraft/auth/AccountList.h>
#include <net/ApiRequest.h>
#include <net/NetJob.h>
#include <news/NewsChecker.h>
#include <tools/BaseProfiler.h>
#include <updater/ExternalUpdater.h>
#include "InstanceWindow.h"

#include "settings/Setting.h"
#include "ui/GuiUtil.h"
#include "ui/ViewLogWindow.h"
#include "ui/dialogs/AboutDialog.h"
#include "ui/dialogs/CopyInstanceDialog.h"
#include "ui/dialogs/CreateShortcutDialog.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/ExportInstanceDialog.h"
#include "ui/dialogs/ExportPackDialog.h"
#include "ui/dialogs/IconPickerDialog.h"
#include "ui/dialogs/ImportResourceDialog.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/dialogs/NewsDialog.h"
#include "ui/dialogs/ProgressDialog.h"
#include "ui/instanceview/InstanceDelegate.h"
#include "ui/instanceview/InstanceProxyModel.h"
#include "ui/instanceview/InstanceView.h"
#include "ui/pages/global/Aria2MonitorPanel.h"
#include "ui/pages/global/TerracottaOnlinePanel.h"
#include "ui/pages/global/YukariConnectOnlinePanel.h"
#include "ui/themes/ITheme.h"
#include "ui/themes/ThemeManager.h"
#include "ui/widgets/EditableLabel.h"
#include "ui/widgets/LabeledToolButton.h"
#include "ui/widgets/ServerPreviewWidget.h"
#include "ui/widgets/UserHeaderWidget.h"
#include "ui/widgets/WideBar.h"

#include "minecraft/PackProfile.h"
#include "minecraft/update/AssetUpdateTask.h"
#include "minecraft/VersionFile.h"
#include "minecraft/WorldList.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/ResourcePackFolderModel.h"
#include "minecraft/mod/ShaderPackFolderModel.h"
#include "minecraft/mod/TexturePackFolderModel.h"
#include "minecraft/mod/tasks/LocalResourceParse.h"

#include "modplatform/ModIndex.h"
#include "modplatform/flame/FlameAPI.h"
#include "modplatform/modrinth/ModrinthAPI.h"
#include "modplatform/flame/FlameModIndex.h"

#include "KonamiCode.h"

#include "InstanceCopyTask.h"
#include "InstanceDirUpdate.h"

#include "Json.h"

#include "MMCTime.h"

namespace {
QString accountActionLabel(const MinecraftAccountPtr& account)
{
    auto label = AccountList::selectionLabel(account).replace('&', "&&");
    return account->isInUse() ? QObject::tr("%1 (in use)").arg(label) : label;
}
}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    setWindowIcon(APPLICATION->logo());
    setWindowTitle(APPLICATION->applicationDisplayName());
#ifndef QT_NO_ACCESSIBILITY
    setAccessibleName(BuildConfig.LAUNCHER_DISPLAYNAME);
#endif

    // instance toolbar stuff
    {
        // Qt doesn't like vertical moving toolbars, so we have to force them...
        // See https://github.com/PolyMC/PolyMC/issues/493
        connect(ui->instanceToolBar, &QToolBar::orientationChanged,
                [this](Qt::Orientation) { ui->instanceToolBar->setOrientation(Qt::Vertical); });

        // if you try to add a widget to a toolbar in a .ui file
        // qt designer will delete it when you save the file >:(
        changeIconButton = new LabeledToolButton(this);
        changeIconButton->setObjectName(QStringLiteral("changeIconButton"));
        changeIconButton->setIcon(QIcon::fromTheme("news"));
        changeIconButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        connect(changeIconButton, &QToolButton::clicked, this, &MainWindow::on_actionChangeInstIcon_triggered);
        ui->instanceToolBar->insertWidgetBefore(ui->actionLaunchInstance, changeIconButton);

        m_nameLabel = new EditableLabel(this);
        m_nameLabel->setObjectName(QStringLiteral("nameLabel"));
        m_nameLabel->setText(tr("No Instance Selected"));
        connect(m_nameLabel, &EditableLabel::textChanged, this, &MainWindow::commitInstanceName);
        connect(m_nameLabel, &EditableLabel::editConflict, this, [this] {
            statusBar()->showMessage(tr("The instance name changed in another session. Your edit was not saved."), 6000);
        });
        ui->instanceToolBar->insertWidgetBefore(ui->actionLaunchInstance, m_nameLabel);

        ui->instanceToolBar->insertSeparator(ui->actionLaunchInstance);

        m_instanceLock = new QAction(QIcon::fromTheme("object-locked"), tr("Lock instance"), this);
        m_instanceLock->setObjectName(QStringLiteral("actionLockInstance"));
        m_instanceLock->setCheckable(true);
        ui->instanceToolBar->insertActionBefore(ui->actionEditInstance, m_instanceLock);
        auto& collaboration = InstanceCollaboration::instance();
        collaboration.observe();
        connect(m_instanceLock, &QAction::triggered, this, [this](bool acquire) {
            if (!m_selectedInstance) return;
            if (acquire && ClassicInstanceAccess::readOnly(m_selectedInstance->id())) {
                updateInstanceLock();
                return;
            }
            const auto result = InstanceCollaboration::instance().lock(m_selectedInstance->id(), ClassicInstanceAccess::session, acquire);
            updateInstanceLock();
            if (!result.value("ok").toBool())
                QMessageBox::warning(this, tr("Instance lock"), result.value("error").toString());
        });
        connect(&collaboration, &InstanceCollaboration::changed, this, [this](const QString& id, const QStringList& fields) {
            if (!m_selectedInstance) return;
            if (id.isEmpty()) {
                if (fields.contains("all") || fields.contains("storeAccess")) updateInstanceLock();
                return;
            }
            if (id != m_selectedInstance->id()) return;
            if (fields.contains("lock")) updateInstanceLock();
            if (fields.contains("name")) m_nameLabel->setText(m_selectedInstance->name());
            if (fields.contains("iconKey")) updateInstanceToolIcon(m_selectedInstance->iconKey());
        });

        // restore the instance toolbar settings
        const auto setting_name = QString("WideBarVisibility_%1").arg(ui->instanceToolBar->objectName());
        instanceToolbarSetting = APPLICATION->settings()->getOrRegisterSetting(setting_name);

        ui->instanceToolBar->setVisibilityState(QByteArray::fromBase64(instanceToolbarSetting->get().toString().toUtf8()));
        updateInstanceToolbarWidth();

        ui->instanceToolBar->addContextMenuAction(ui->newsToolBar->toggleViewAction());
        ui->instanceToolBar->addContextMenuAction(ui->instanceToolBar->toggleViewAction());
        ui->instanceToolBar->addContextMenuAction(ui->actionToggleStatusBar);
        ui->instanceToolBar->addContextMenuAction(ui->actionLockToolbars);
    }

    // set the menu for the folders help, accounts, and export tool buttons
    {
        auto foldersMenuButton = dynamic_cast<QToolButton*>(ui->mainToolBar->widgetForAction(ui->actionFoldersButton));
        ui->actionFoldersButton->setMenu(ui->foldersMenu);
        foldersMenuButton->setPopupMode(QToolButton::InstantPopup);

        helpMenuButton = dynamic_cast<QToolButton*>(ui->mainToolBar->widgetForAction(ui->actionHelpButton));
        ui->actionHelpButton->setMenu(new QMenu(this));
        ui->actionHelpButton->menu()->addActions(ui->helpMenu->actions());
        ui->actionHelpButton->menu()->removeAction(ui->actionCheckUpdate);
#ifdef Q_OS_WIN
        auto* backups = ui->helpMenu->addAction(tr("Update backups…"), this, [this] { manageUpdateBackups(false); });
        ui->actionHelpButton->menu()->addAction(backups);
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && !isMinimized())
                manageUpdateBackups(true);
        });
#endif
        helpMenuButton->setPopupMode(QToolButton::InstantPopup);

        auto accountMenuButton = dynamic_cast<QToolButton*>(ui->mainToolBar->widgetForAction(ui->actionAccountsButton));
        accountMenuButton->setPopupMode(QToolButton::InstantPopup);

        auto exportInstanceMenu = new QMenu(this);
        exportInstanceMenu->addAction(ui->actionExportInstanceZip);
        exportInstanceMenu->addAction(ui->actionExportInstanceMrPack);
        exportInstanceMenu->addAction(ui->actionExportInstanceFlamePack);
        ui->actionExportInstance->setMenu(exportInstanceMenu);
    }

    // hide, disable and show stuff
    {
        ui->actionReportBug->setVisible(!BuildConfig.BUG_TRACKER_URL.isEmpty());
        ui->actionMATRIX->setVisible(!BuildConfig.MATRIX_URL.isEmpty());
        ui->actionDISCORD->setVisible(!BuildConfig.DISCORD_URL.isEmpty());
        ui->actionREDDIT->setVisible(!BuildConfig.SUBREDDIT_URL.isEmpty());

        ui->actionCheckUpdate->setVisible(APPLICATION->updaterEnabled());

#ifndef Q_OS_MAC
        ui->actionAddToPATH->setVisible(false);
#endif

        // disabled until we have an instance selected
        ui->instanceToolBar->setEnabled(false);
        setInstanceActionsEnabled(false);

        // add a close button at the end of the main toolbar when running on gamescope / steam deck
        // this is only needed on gamescope because it defaults to an X11/XWayland session and
        // does not implement decorations
        if (DesktopServices::desktopEnvironment() == "gamescope") {
            ui->mainToolBar->addAction(ui->actionCloseWindow);
        }

        ui->actionViewJavaFolder->setEnabled(BuildConfig.JAVA_DOWNLOADER_ENABLED);
    }

    {  // logs viewing
        connect(ui->actionViewLog, &QAction::triggered, this, [] { APPLICATION->showLogWindow(); });
    }

    m_aria2MonitorAction = new QAction(QIcon::fromTheme("download"), tr("aria2 Monitor..."), this);
    m_aria2MonitorAction->setToolTip(tr("Open the aria2 download monitor."));
    connect(m_aria2MonitorAction, &QAction::triggered, this, &MainWindow::on_actionAria2Monitor_triggered);
    ui->viewMenu->addAction(m_aria2MonitorAction);

    // add the toolbar toggles to the view menu
    ui->viewMenu->addAction(ui->instanceToolBar->toggleViewAction());
    ui->viewMenu->addAction(ui->newsToolBar->toggleViewAction());

    updateThemeMenu();
    updateMainToolBar();
    // OSX magic.
    setUnifiedTitleAndToolBarOnMac(true);

    // Global shortcuts
    {
        // you can't set QKeySequence::StandardKey shortcuts in qt designer >:(
        ui->actionAddInstance->setShortcut(QKeySequence::New);
        ui->actionSettings->setShortcut(QKeySequence::Preferences);
        ui->actionUndoTrashInstance->setShortcut(QKeySequence::Undo);
        ui->actionDeleteInstance->setShortcuts({ QKeySequence(tr("Backspace")), QKeySequence::Delete });
        ui->actionCloseWindow->setShortcut(QKeySequence::Close);
        connect(ui->actionCloseWindow, &QAction::triggered, APPLICATION, &Application::closeCurrentWindow);

        // FIXME: This is kinda weird. and bad. We need some kind of managed shutdown.
        auto q = new QShortcut(QKeySequence::Quit, this);
        connect(q, &QShortcut::activated, APPLICATION, &Application::quit);
    }

    // Konami Code
    {
        secretEventFilter = new KonamiCode(this);
        connect(secretEventFilter, &KonamiCode::triggered, this, &MainWindow::konamiTriggered);
    }

    // Add the news label to the news toolbar.
    {
        m_newsChecker.reset(new NewsChecker(APPLICATION->network(), BuildConfig.NEWS_RSS_URL));
        newsLabel = new QToolButton();
        newsLabel->setIcon(QIcon::fromTheme("news"));
        newsLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        newsLabel->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        newsLabel->setFocusPolicy(Qt::NoFocus);
        ui->newsToolBar->insertWidget(ui->actionMoreNews, newsLabel);

        connect(newsLabel, &QAbstractButton::clicked, this, &MainWindow::newsButtonClicked);
        connect(m_newsChecker.get(), &NewsChecker::newsLoaded, this, &MainWindow::updateNewsLabel);
        updateNewsLabel();

        bool showNews = APPLICATION->settings()->get("ShowNewsBar").toBool();
        ui->newsToolBar->setVisible(showNews);
        connect(ui->newsToolBar, &QToolBar::visibilityChanged, this,
                [](bool visible) { APPLICATION->settings()->set("ShowNewsBar", visible); });
    }

    // Create the instance list widget
    {
        view = new InstanceView(ui->centralWidget);

        view->setSelectionMode(QAbstractItemView::ExtendedSelection);
        ui->actionChangeInstGroup->setToolTip(tr("Ctrl-click multiple instances to change their group together."));
        // FIXME: leaks ListViewDelegate
        auto delegate = new ListViewDelegate(this);
        view->setItemDelegate(delegate);
        view->setFrameShape(QFrame::NoFrame);
        // do not show ugly blue border on the mac
        view->setAttribute(Qt::WA_MacShowFocusRect, false);
        connect(delegate, &ListViewDelegate::textChanged, this, &MainWindow::handleInstanceRename);

        view->installEventFilter(this);
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(view, &QWidget::customContextMenuRequested, this, &MainWindow::showInstanceContextMenu);
        connect(view, &InstanceView::droppedURLs, this, &MainWindow::processURLs, Qt::QueuedConnection);

        proxymodel = new InstanceProxyModel(this);
        proxymodel->setSourceModel(APPLICATION->instances());
        proxymodel->sort(0);
        connect(proxymodel, &InstanceProxyModel::dataChanged, this, &MainWindow::instanceDataChanged);

        view->setModel(proxymodel);
        view->setSourceOfGroupCollapseStatus(
            [](const QString& groupName) -> bool { return APPLICATION->instances()->isGroupCollapsed(groupName); });
        connect(view, &InstanceView::groupStateChanged, APPLICATION->instances(), &InstanceList::on_GroupStateChanged);

        ui->horizontalLayout->addWidget(view);
        if (APPLICATION->settings()->get("UseNewUI").toBool()) {
            setupNewLayout();
            // Set uniform button widths for mainToolBar
            setToolBarButtonWidths(ui->mainToolBar);
            m_newLayoutActive = true;
        } else {
            m_newLayoutActive = false;
        }
    }
    // The cat background
    {
        // set the cat action priority here so you can still see the action in qt designer
        ui->actionCAT->setPriority(QAction::LowPriority);
        updateCatState();
        connect(ui->actionCAT, &QAction::toggled, this, &MainWindow::onCatToggled);
        connect(APPLICATION, &Application::currentCatChanged, this, &MainWindow::onCatChanged);
    }

    // Togglable status bar
    {
        bool statusBarVisible = APPLICATION->settings()->get("StatusBarVisible").toBool();
        ui->actionToggleStatusBar->setChecked(statusBarVisible);
        connect(ui->actionToggleStatusBar, &QAction::toggled, this, &MainWindow::setStatusBarVisibility);
        setStatusBarVisibility(statusBarVisible);
    }

    // Lock toolbars
    {
        bool toolbarsLocked = APPLICATION->settings()->get("ToolbarsLocked").toBool();
        ui->actionLockToolbars->setChecked(toolbarsLocked);
        connect(ui->actionLockToolbars, &QAction::toggled, this, &MainWindow::lockToolbars);
        lockToolbars(toolbarsLocked);
    }
    // start instance when double-clicked
    connect(view, &InstanceView::activated, this, &MainWindow::instanceActivated);

    // track the selection -- update the instance toolbar
    connect(view->selectionModel(), &QItemSelectionModel::currentChanged, this, &MainWindow::instanceChanged);

    // track icon changes and update the toolbar!
    connect(APPLICATION->icons(), &IconList::iconUpdated, this, &MainWindow::iconUpdated);

    // model reset -> selection is invalid. All the instance pointers are wrong.
    connect(APPLICATION->instances(), &InstanceList::dataIsInvalid, this, &MainWindow::selectionBad);

    // handle newly added instances
    connect(APPLICATION->instances(), &InstanceList::instanceSelectRequest, this, &MainWindow::instanceSelectRequest);

    // When the global settings page closes, we want to know about it and update our state
    connect(APPLICATION, &Application::globalSettingsApplied, this, &MainWindow::globalSettingsClosed);

    m_statusLeft = new QLabel(tr("No instance selected"), this);
    m_statusCenter = new QLabel(tr("Total playtime: 0s"), this);
    m_statusTerracotta = new QLabel(this);
    m_statusYukariConnect = new QLabel(this);
    statusBar()->addPermanentWidget(m_statusLeft, 1);
    statusBar()->addPermanentWidget(m_statusCenter, 0);
    statusBar()->addPermanentWidget(m_statusTerracotta, 0);
    statusBar()->addPermanentWidget(m_statusYukariConnect, 0);

    // Connect to Terracotta state changes to update status bar
    connect(&Terracotta::instance(), &Terracotta::stateChanged, this,
            [this](const TerracottaTypes::StateResponse& state) { updateTerracottaStatus(state); });
    connect(&Terracotta::instance(), &Terracotta::availabilityChanged, this, [this](bool available) {
        if (!available) {
            m_statusTerracotta->setText(tr("Terracotta: Not available"));
            m_statusTerracotta->setStyleSheet("color: red;");
        }
    });
    // Initialize Terracotta status
    updateTerracottaStatus(TerracottaTypes::StateResponse{});

    // Connect to YukariConnect state changes to update status bar
    connect(&YukariConnect::instance(), &YukariConnect::stateChanged, this,
            [this](const YukariConnectTypes::StateResponse& state) { updateYukariConnectStatus(state); });
    connect(&YukariConnect::instance(), &YukariConnect::availabilityChanged, this, [this](bool available) {
        if (!available) {
            m_statusYukariConnect->setText(tr("Yukari: Not available"));
            m_statusYukariConnect->setStyleSheet("color: red;");
        }
    });
    // Initialize YukariConnect status
    updateYukariConnectStatus(YukariConnectTypes::StateResponse{});

    // Initialize multiplayer feature visibility based on settings
    updateMultiplayerFeatureVisibility();

    // Add "manage accounts" button, right align
    m_accountsSpacer = new QWidget();
    m_accountsSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    ui->mainToolBar->insertWidget(ui->actionAccountsButton, m_accountsSpacer);

    // React to UseNewUI toggles instantly
    // Do not live-switch UI layout; apply on restart only

    // Use undocumented property... https://stackoverflow.com/questions/7121718/create-a-scrollbar-in-a-submenu-qt
    ui->accountsMenu->setStyleSheet("QMenu { menu-scrollable: 1; }");

    connect(ui->actionNoDefaultAccount, &QAction::triggered, this, &MainWindow::changeActiveAccount);

    // Update the menu when the active account changes.
    // Shouldn't have to use lambdas here like this, but if I don't, the compiler throws a fit.
    // Template hell sucks...
    connect(APPLICATION->accounts(), &AccountList::defaultAccountChanged, this, &MainWindow::defaultAccountChanged);
    connect(APPLICATION->accounts(), &AccountList::listChanged, this, &MainWindow::defaultAccountChanged);

    // Show initial account
    defaultAccountChanged();

    // TODO: refresh accounts here?
    // auto accounts = APPLICATION->accounts();

    // load the news
    {
        if (qEnvironmentVariableIsEmpty("LUNA_DISABLE_BACKGROUND_DOWNLOADS"))
            m_newsChecker->reloadNews();
        updateNewsLabel();
    }

    if (APPLICATION->updaterEnabled()) {
        bool updatesAllowed = APPLICATION->updatesAreAllowed();
        updatesAllowedChanged(updatesAllowed);

        connect(ui->actionCheckUpdate, &QAction::triggered, this, &MainWindow::checkForUpdates);

        // set up the updater object.
        auto updater = APPLICATION->updater();

        if (updater) {
            connect(updater, &ExternalUpdater::canCheckForUpdatesChanged, this, &MainWindow::updatesAllowedChanged);
        }
    }

    connect(ui->actionUndoTrashInstance, &QAction::triggered, this, &MainWindow::undoTrashInstance);

    setSelectedInstanceById(APPLICATION->settings()->get("SelectedInstance").toString());

    // removing this looks stupid
    view->setFocus();

    retranslateUi();
}

// macOS always has a native menu bar, so these fixes are not applicable
// Other systems may or may not have a native menu bar (most do not - it seems like only Ubuntu Unity does)
#ifndef Q_OS_MAC
void MainWindow::keyReleaseEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Alt && !APPLICATION->settings()->get("MenuBarInsteadOfToolBar").toBool())
        ui->menuBar->setVisible(!ui->menuBar->isVisible());
    else
        QMainWindow::keyReleaseEvent(event);
}
#endif

void MainWindow::retranslateUi()
{
    if (m_selectedInstance) {
        m_statusLeft->setText(m_selectedInstance->getStatusbarDescription());
    } else {
        m_statusLeft->setText(tr("No instance selected"));
    }

    ui->retranslateUi(this);
    if (m_instanceLock) updateInstanceLock();

    defaultAccountChanged();

    changeIconButton->setToolTip(ui->actionChangeInstIcon->toolTip());
    if (!m_selectedInstance)
        m_nameLabel->setText(tr("No Instance Selected"));
    m_nameLabel->setToolTip(ui->actionRenameInstance->toolTip());

    // replace the %1 with the launcher display name in some actions
    if (helpMenuButton->toolTip().contains("%1"))
        helpMenuButton->setToolTip(helpMenuButton->toolTip().arg(BuildConfig.LAUNCHER_DISPLAYNAME));

    for (auto action : ui->helpMenu->actions()) {
        if (action->text().contains("%1"))
            action->setText(action->text().arg(BuildConfig.LAUNCHER_DISPLAYNAME));
        if (action->toolTip().contains("%1"))
            action->setToolTip(action->toolTip().arg(BuildConfig.LAUNCHER_DISPLAYNAME));
    }
}

MainWindow::~MainWindow() {}

QMenu* MainWindow::createPopupMenu()
{
    QMenu* filteredMenu = QMainWindow::createPopupMenu();
    filteredMenu->removeAction(ui->mainToolBar->toggleViewAction());

    filteredMenu->addAction(ui->actionToggleStatusBar);
    filteredMenu->addAction(ui->actionLockToolbars);

    return filteredMenu;
}
void MainWindow::setStatusBarVisibility(bool state)
{
    statusBar()->setVisible(state);
    APPLICATION->settings()->set("StatusBarVisible", state);
}
void MainWindow::lockToolbars(bool state)
{
    ui->mainToolBar->setMovable(!state);
    ui->instanceToolBar->setMovable(!state);
    ui->newsToolBar->setMovable(!state);
    APPLICATION->settings()->set("ToolbarsLocked", state);
}

void MainWindow::konamiTriggered()
{
    QString gradient =
        " stop:0 rgba(125, 0, 0, 255), stop:0.166 rgba(125, 125, 0, 255), stop:0.333 rgba(0, 125, 0, 255), stop:0.5 rgba(0, 125, 125, "
        "255), stop:0.666 rgba(0, 0, 125, 255), stop:0.833 rgba(125, 0, 125, 255), stop:1 rgba(125, 0, 0, 255));";
    QString stylesheet = "background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:0," + gradient;
    if (ui->mainToolBar->styleSheet() == stylesheet) {
        ui->mainToolBar->setStyleSheet("");
        ui->instanceToolBar->setStyleSheet("");
        ui->centralWidget->setStyleSheet("");
        ui->newsToolBar->setStyleSheet("");
        ui->statusBar->setStyleSheet("");
        qDebug() << "Super Secret Mode DEACTIVATED!";
    } else {
        ui->mainToolBar->setStyleSheet(stylesheet);
        ui->instanceToolBar->setStyleSheet("background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:0, y2:1," + gradient);
        ui->centralWidget->setStyleSheet("background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:1," + gradient);
        ui->newsToolBar->setStyleSheet(stylesheet);
        ui->statusBar->setStyleSheet(stylesheet);
        qDebug() << "Super Secret Mode ACTIVATED!";
    }
}

void MainWindow::showInstanceContextMenu(const QPoint& pos)
{
    QList<QAction*> actions;

    QAction* actionSep = new QAction("", this);
    actionSep->setSeparator(true);

    bool onInstance = view->indexAt(pos).isValid();
    if (onInstance) {
        const auto count = view->selectionModel()->selectedIndexes().size();
        if (count > 1) {
            QMenu menu(this);
            menu.addAction(tr("Change group for %1 instances...").arg(count), this, &MainWindow::on_actionChangeInstGroup_triggered);
            menu.exec(view->viewport()->mapToGlobal(pos));
            return;
        }
        // reuse the file menu actions
        actions = ui->fileMenu->actions();

        // remove the add instance action, launcher settings action and close action
        actions.removeFirst();
        actions.removeLast();
        actions.removeLast();

        actions.prepend(ui->actionChangeInstIcon);
        actions.prepend(ui->actionRenameInstance);
        actions.prepend(m_instanceLock);

        // add header
        actions.prepend(actionSep);
        QAction* actionVoid = new QAction(m_selectedInstance->name(), this);
        actionVoid->setEnabled(false);
        actions.prepend(actionVoid);

        const QPointer<BaseInstance> instance = m_selectedInstance;
        QAction* actionEnhancedOffline = new QAction(tr("Launch Enhanced Offline"), this);
        actionEnhancedOffline->setToolTip(
            tr("Launch with the cached UUID, profile and textures through the local Yggdrasil service."));
        actionEnhancedOffline->setEnabled(instance && !ClassicInstanceAccess::locked(instance->id()) && instance->canLaunch() && !instance->traits().contains("server"));
        connect(actionEnhancedOffline, &QAction::triggered, this, [instance] {
            if (instance && !ClassicInstanceAccess::locked(instance->id()))
                APPLICATION->launch(instance, LaunchMode::Normal, nullptr, nullptr, QString(), true);
        });
        const auto launchIndex = actions.indexOf(ui->actionLaunchInstance);
        if (launchIndex >= 0)
            actions.insert(launchIndex + 1, actionEnhancedOffline);

        QAction* actionSep2 = new QAction("", this);
        actionSep2->setSeparator(true);
        QAction* actionVerifyAssets = new QAction(tr("Verify asset integrity..."), this);
        connect(actionVerifyAssets, &QAction::triggered, this, &MainWindow::on_actionVerifyAssets_triggered);
        actions.append(actionSep2);
        actionVerifyAssets->setEnabled(!ClassicInstanceAccess::locked(instance->id()));
        actions.append(actionVerifyAssets);

        // Keep physical Store migration discoverable from the desktop UI.
        // The source is copied transactionally and the original is retained;
        // the CLI/API additionally exposes an explicit move mode.
        QAction* actionTransfer = new QAction(tr("Copy to another instance directory..."), this);
        actionTransfer->setEnabled(instance && !ClassicInstanceAccess::lockedByOther(instance->id()) && !instance->isRunning() && QFileInfo::exists(QDir(instance->instanceRoot()).filePath("instance.cfg")));
        connect(actionTransfer, &QAction::triggered, this, [this, instance] {
            if (!instance) return;
            QStringList labels;
            QStringList ids;
            for (const auto& value : APPLICATION->instanceStoresStatus()) {
                const auto store = value.toObject();
                if (store.value("format").toString() != QStringLiteral("prism") || !store.value("enabled").toBool() || !store.value("writable").toBool())
                    continue;
                const auto path = QDir::cleanPath(store.value("path").toString());
                if (QDir::cleanPath(QFileInfo(instance->instanceRoot()).absolutePath()) == path) continue;
                labels.append(QStringLiteral("%1 — %2").arg(store.value("name").toString(), QDir::toNativeSeparators(path)));
                ids.append(store.value("id").toString());
            }
            if (labels.isEmpty()) {
                QMessageBox::information(this, tr("Instance directories"), tr("No other enabled writable Prism instance directory is available."));
                return;
            }
            bool accepted = false;
            const auto selected = QInputDialog::getItem(this, tr("Copy instance"), tr("Destination instance directory:"), labels, 0, false, &accepted);
            if (!accepted) return;
            const auto row = labels.indexOf(selected);
            if (row < 0) return;
            const auto store = APPLICATION->instanceStores()->find(ids.at(row));
            if (!store || !store->isPrism() || !store->enabled || !store->writable || !instance || instance->isRunning() ||
                ClassicInstanceAccess::lockedByOther(instance->id())) return;
            const auto source = QFileInfo(instance->instanceRoot()).absoluteFilePath();
            const auto destination = QDir(store->path).filePath(QFileInfo(source).fileName());
            const auto denied = InstanceCollaboration::checkDestination(destination);
            if (!denied.isEmpty()) {
                QMessageBox::warning(this, tr("Copy instance"), denied.value("error").toString());
                return;
            }
            if (QFileInfo::exists(destination)) {
                QMessageBox::warning(this, tr("Copy instance"), tr("The destination already contains an instance with this name."));
                return;
            }
            if (!QDir().mkpath(store->path)) {
                QMessageBox::critical(this, tr("Copy instance"), tr("Could not create the destination instance directory."));
                return;
            }
            // Never stage inside the source or let discovery see a duplicate UUID.
            const auto root = QFileInfo(store->path).canonicalFilePath();
            const auto sourceRoot = QFileInfo(source).canonicalFilePath();
            const auto relative = QDir(sourceRoot).relativeFilePath(root);
            if (sourceRoot.isEmpty() || root.isEmpty() || (QDir::isRelativePath(relative) && relative != ".." && !relative.startsWith("../"))) {
                QMessageBox::warning(this, tr("Copy instance"), tr("Invalid destination instance directory."));
                return;
            }
            QTemporaryDir temporary(QDir(root).filePath(".transfer-XXXXXX"));
            if (!temporary.isValid()) {
                QMessageBox::critical(this, tr("Copy instance"), tr("Could not create the destination instance directory."));
                return;
            }
            const auto staging = temporary.filePath("payload");
            FS::copy copier(source, staging);
            copier.overwrite(false);
            const auto config = QDir(staging).filePath("instance.cfg");
            if (!copier() || !QFileInfo(config).isFile() || !INISettingsObject(config).resetCopiedIdentity() ||
                !QDir().rename(staging, destination)) {
                QMessageBox::critical(this, tr("Copy instance"), tr("Could not complete the instance copy."));
                return;
            }
            APPLICATION->instances()->loadList();
        });
        actions.append(actionTransfer);
        if (instance && instance->traits().contains(QStringLiteral("vanilla-compatible"))) {
            QAction* actionConvert = new QAction(tr("Convert to Prism copy..."), this);
            actionConvert->setEnabled(!ClassicInstanceAccess::locked(instance->id()));
            connect(actionConvert, &QAction::triggered, this, [this, instance] {
                QStringList labels;
                QStringList ids;
                for (const auto& value : APPLICATION->instanceStoresStatus()) {
                    const auto store = value.toObject();
                    if (store.value("format").toString() != QStringLiteral("prism") || !store.value("enabled").toBool() || !store.value("writable").toBool()) continue;
                    labels.append(QStringLiteral("%1 — %2").arg(store.value("name").toString(), QDir::toNativeSeparators(store.value("path").toString())));
                    ids.append(store.value("id").toString());
                }
                if (labels.isEmpty()) {
                    QMessageBox::warning(this, tr("Convert instance"), tr("No enabled writable Prism instance directory is available."));
                    return;
                }
                bool accepted = false;
                const auto selected = QInputDialog::getItem(this, tr("Convert instance"), tr("Destination instance directory:"), labels, 0, false, &accepted);
                if (!accepted) return;
                const auto row = labels.indexOf(selected);
                if (row < 0) return;
                if (!instance) return;
                bool nameAccepted = false;
                const auto name = QInputDialog::getText(this, tr("Convert instance"), tr("New instance name:"), QLineEdit::Normal,
                                                        instance->name(), &nameAccepted).trimmed();
                if (!nameAccepted || name.isEmpty()) return;
                bool groupAccepted = false;
                const auto group = QInputDialog::getText(this, tr("Convert instance"), tr("Group (optional):"), QLineEdit::Normal,
                                                         QString(), &groupAccepted).trimmed();
                const auto* store = APPLICATION->instanceStores()->find(ids.at(row));
                if (!groupAccepted || !instance || ClassicInstanceAccess::locked(instance->id()) || !store || !store->isPrism() ||
                    !store->enabled || !store->writable || !InstanceCollaboration::checkDestination(store->path).isEmpty()) return;

                QJsonObject parameters{
                    { "source", instance->instanceRoot() },
                    { "targetStoreId", store->id },
                    { "name", name },
                    { "group", group },
                    { "copyGameContent", true },
                };
                auto task = std::make_unique<VanillaConversionTask>(VanillaConversionTask::Mode::Import, std::move(parameters));
                ProgressDialog progress(this);
                progress.execWithTask(static_cast<Task*>(task.get()));
                const auto report = task->report();
                if (!report.succeeded) {
                    const auto message = report.error.isEmpty() ? report.blockers.join('\n') : report.error;
                    QMessageBox::critical(this, tr("Convert instance"), message.isEmpty() ? tr("The conversion failed.") : message);
                    return;
                }
                APPLICATION->instances()->loadList();
                if (!group.isEmpty() && !report.destination.isEmpty()) {
                    for (int i = 0; i < APPLICATION->instances()->count(); ++i) {
                        auto* converted = APPLICATION->instances()->at(i);
                        if (QDir::cleanPath(converted->instanceRoot()) == QDir::cleanPath(report.destination) &&
                            !ClassicInstanceAccess::locked(converted->id())) {
                            APPLICATION->instances()->setInstanceGroup(converted->id(), group);
                            break;
                        }
                    }
                }
                if (!report.warnings.isEmpty())
                    CustomMessageBox::selectable(this, tr("Conversion warnings"), report.warnings.join('\n'), QMessageBox::Warning)->exec();
            });
            actions.append(actionConvert);
        }
    } else {
        auto group = view->groupNameAt(pos);

        QAction* actionVoid = new QAction(group.isNull() ? BuildConfig.LAUNCHER_DISPLAYNAME : group, this);
        actionVoid->setEnabled(false);

        QAction* actionCreateInstance = new QAction(tr("&Create instance"), this);
        actionCreateInstance->setToolTip(ui->actionAddInstance->toolTip());
        if (!group.isNull()) {
            QVariantMap instance_action_data;
            instance_action_data["group"] = group;
            actionCreateInstance->setData(instance_action_data);
        }

        connect(actionCreateInstance, &QAction::triggered, this, &MainWindow::on_actionAddInstance_triggered);

        actions.prepend(actionSep);
        actions.prepend(actionVoid);
        actions.append(actionCreateInstance);
        if (!group.isNull()) {
            QAction* actionDeleteGroup = new QAction(tr("&Delete group"), this);
            connect(actionDeleteGroup, &QAction::triggered, this, [this, group] { deleteGroup(group); });
            actions.append(actionDeleteGroup);

            QAction* actionRenameGroup = new QAction(tr("&Rename group"), this);
            connect(actionRenameGroup, &QAction::triggered, this, [this, group] { renameGroup(group); });
            actions.append(actionRenameGroup);
        }
    }
    QMenu myMenu;
    myMenu.addActions(actions);
    /*
    if (onInstance)
        myMenu.setEnabled(m_selectedInstance->canLaunch());
    */
    myMenu.exec(view->mapToGlobal(pos));
}

void MainWindow::updateMainToolBar()
{
    ui->menuBar->setVisible(APPLICATION->settings()->get("MenuBarInsteadOfToolBar").toBool());
    ui->mainToolBar->setVisible(ui->menuBar->isNativeMenuBar() || !APPLICATION->settings()->get("MenuBarInsteadOfToolBar").toBool());
}

void MainWindow::updateInstanceToolbarWidth()
{
    const bool fixedWidth = APPLICATION->settings()->get("InstanceToolbarFixedWidth").toBool();
    if (fixedWidth == m_instanceToolbarFixedWidth)
        return;

    ui->instanceToolBar->setUniformWidths(fixedWidth);
    m_instanceToolbarFixedWidth = fixedWidth;
}

void MainWindow::updateLaunchButton()
{
    QMenu* launchMenu = ui->actionLaunchInstance->menu();
    if (launchMenu)
        launchMenu->clear();
    else
        launchMenu = new QMenu(this);
    ClassicInstanceAccess::populateLaunchMenu(launchMenu, m_selectedInstance);
    ui->actionLaunchInstance->setMenu(launchMenu);
}

void MainWindow::updateThemeMenu()
{
    QMenu* themeMenu = ui->actionChangeTheme->menu();

    if (themeMenu) {
        themeMenu->clear();
    } else {
        themeMenu = new QMenu(this);
    }

    auto themes = APPLICATION->themeManager()->getValidApplicationThemes();

    QActionGroup* themesGroup = new QActionGroup(this);

    for (auto* theme : themes) {
        QAction* themeAction = themeMenu->addAction(theme->name());

        themeAction->setCheckable(true);
        if (APPLICATION->settings()->get("ApplicationTheme").toString() == theme->id()) {
            themeAction->setChecked(true);
        }
        themeAction->setActionGroup(themesGroup);

        connect(themeAction, &QAction::triggered, [theme]() {
            APPLICATION->themeManager()->setApplicationTheme(theme->id());
            APPLICATION->settings()->set("ApplicationTheme", theme->id());
        });
    }

    ui->actionChangeTheme->setMenu(themeMenu);
}

void MainWindow::repopulateAccountsMenu()
{
    // Both menus share the actions. Retire them together after any trigger in progress.
    if (auto group = ui->actionNoDefaultAccount->actionGroup()) {
        group->setEnabled(false);
        group->removeAction(ui->actionNoDefaultAccount);
        ui->actionNoDefaultAccount->setEnabled(true);
        group->deleteLater();
    }
    ui->accountsMenu->clear();

    // NOTE: this is done so the accounts button text is not set to the accounts menu title
    QMenu* accountsButtonMenu = ui->actionAccountsButton->menu();
    if (accountsButtonMenu) {
        accountsButtonMenu->clear();
    } else {
        accountsButtonMenu = new QMenu(this);
        ui->actionAccountsButton->setMenu(accountsButtonMenu);
    }

    auto accounts = APPLICATION->accounts();
    MinecraftAccountPtr defaultAccount = accounts->defaultAccount();

    QActionGroup* accountsGroup = new QActionGroup(this);

    if (accounts->count() <= 0) {
        ui->actionNoAccountsAdded->setEnabled(false);
        ui->accountsMenu->addAction(ui->actionNoAccountsAdded);
    } else {
        // TODO: Nicer way to iterate?
        for (int i = 0; i < accounts->count(); i++) {
            MinecraftAccountPtr account = accounts->at(i);
            auto profileLabel = accountActionLabel(account);
            QAction* action = new QAction(profileLabel, accountsGroup);
            action->setData(account->internalId());
            action->setCheckable(true);
            action->setActionGroup(accountsGroup);
            if (defaultAccount == account) {
                action->setChecked(true);
            }

            auto face = account->getFace();
            if (!face.isNull()) {
                action->setIcon(face);
            } else {
                action->setIcon(QIcon::fromTheme("noaccount"));
            }

            const int highestNumberKey = 9;
            if (i < highestNumberKey) {
                action->setShortcut(QKeySequence(tr("Ctrl+%1").arg(i + 1)));
            }

            ui->accountsMenu->addAction(action);
            connect(action, &QAction::triggered, this, &MainWindow::changeActiveAccount);
        }
    }

    ui->accountsMenu->addSeparator();

    ui->actionNoDefaultAccount->setChecked(!defaultAccount);
    ui->actionNoDefaultAccount->setActionGroup(accountsGroup);

    ui->accountsMenu->addAction(ui->actionNoDefaultAccount);

    ui->accountsMenu->addSeparator();
    ui->accountsMenu->addAction(ui->actionManageAccounts);

    accountsButtonMenu->addActions(ui->accountsMenu->actions());
}

void MainWindow::updatesAllowedChanged(bool allowed)
{
    if (!APPLICATION->updaterEnabled()) {
        return;
    }
    ui->actionCheckUpdate->setEnabled(allowed);
}

/*
 * Assumes the sender is a QAction
 */
void MainWindow::changeActiveAccount()
{
    const auto action = qobject_cast<QAction*>(sender());
    if (!action) return;
    auto accounts = APPLICATION->accounts();
    if (action == ui->actionNoDefaultAccount) {
        accounts->setDefaultAccount(nullptr);
        return;
    }
    const auto id = action->data().toString();
    const auto account = accounts->resolveAccount(id);
    if (account && account->internalId() == id)
        accounts->setDefaultAccount(account);
}

void MainWindow::defaultAccountChanged()
{
    repopulateAccountsMenu();

    MinecraftAccountPtr account = APPLICATION->accounts()->defaultAccount();

    if (account && !account->profileName().isEmpty()) {
        auto profileLabel = accountActionLabel(account);
        ui->actionAccountsButton->setText(profileLabel);
        auto face = account->getFace();
        if (face.isNull()) {
            ui->actionAccountsButton->setIcon(QIcon::fromTheme("noaccount"));
        } else {
            ui->actionAccountsButton->setIcon(face);
        }
        if (m_userHeaderWidget) {
            m_userHeaderWidget->setAvatar(ui->actionAccountsButton->icon());
            m_userHeaderWidget->setName(profileLabel);
            m_userHeaderWidget->setMenu(ui->accountsMenu);
        }
        return;
    }

    // Set the icon to the "no account" icon.
    ui->actionAccountsButton->setIcon(QIcon::fromTheme("noaccount"));
    ui->actionAccountsButton->setText(tr("Accounts"));
    if (m_userHeaderWidget) {
        m_userHeaderWidget->setAvatar(QIcon::fromTheme("noaccount"));
        m_userHeaderWidget->setName(tr("Accounts"));
        m_userHeaderWidget->setMenu(ui->accountsMenu);
    }
}

bool MainWindow::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == view) {
        if (ev->type() == QEvent::KeyPress) {
            secretEventFilter->input(ev);
            QKeyEvent* keyEvent = static_cast<QKeyEvent*>(ev);
            switch (keyEvent->key()) {
                    /*
                case Qt::Key_Enter:
                case Qt::Key_Return:
                    activateInstance(m_selectedInstance);
                    return true;
                    */
                case Qt::Key_Delete:
                    on_actionDeleteInstance_triggered();
                    return true;
                case Qt::Key_F5:
                    refreshInstances();
                    return true;
                case Qt::Key_F2:
                    on_actionRenameInstance_triggered();
                    return true;
                default:
                    break;
            }
        }
    }
    return QMainWindow::eventFilter(obj, ev);
}

void MainWindow::updateNewsLabel()
{
    if (m_newsChecker->isLoadingNews()) {
        newsLabel->setText(tr("Loading news..."));
        newsLabel->setEnabled(false);
        ui->actionMoreNews->setVisible(false);
    } else {
        QList<NewsEntryPtr> entries = m_newsChecker->getNewsEntries();
        if (entries.length() > 0) {
            newsLabel->setText(entries[0]->title);
            newsLabel->setEnabled(true);
            ui->actionMoreNews->setVisible(true);
        } else {
            newsLabel->setText(tr("No news available."));
            newsLabel->setEnabled(false);
            ui->actionMoreNews->setVisible(false);
        }
    }
}

QList<int> stringToIntList(const QString& string)
{
    QStringList split = string.split(',', Qt::SkipEmptyParts);
    QList<int> out;
    for (int i = 0; i < split.size(); ++i) {
        out.append(split.at(i).toInt());
    }
    return out;
}
QString intListToString(const QList<int>& list)
{
    QStringList slist;
    for (int i = 0; i < list.size(); ++i) {
        slist.append(QString::number(list.at(i)));
    }
    return slist.join(',');
}

void MainWindow::onCatToggled(bool state)
{
    setCatBackground(state);
    APPLICATION->settings()->set("TheCat", state);
}

void MainWindow::updateCatState()
{
    auto settings = APPLICATION->settings();
    const bool enabled = settings->get("EnableCat").toBool();
    const bool visible = settings->get("TheCat").toBool();
    if (!enabled && visible)
        settings->set("TheCat", false);

    ui->actionCAT->setVisible(enabled);
    ui->actionCAT->setChecked(enabled && visible);
    setCatBackground(enabled && visible);
}

void MainWindow::setCatBackground(bool enabled)
{
    view->setPaintCat(enabled);
    view->viewport()->repaint();
}

void ProgressDialog::startDownload(Task* task, const QString& title)
{
    MainWindow* window = nullptr;
    for (auto* widget : QApplication::topLevelWidgets())
        if ((window = qobject_cast<MainWindow*>(widget))) break;
    if (!window) window = APPLICATION->showMainWindow();
    auto* progress = new ProgressDialog(window);
    progress->enableBackground(title);
    task->setParent(progress);
    auto* timer = new QTimer(progress);
    connect(timer, &QTimer::timeout, progress, [progress, task] {
        if (progress->isVisible() && task->isRunning()) progress->refreshFromTask(task);
    });
    connect(progress, &ProgressDialog::cancelRequested, task, [task] { task->abort(); });
    connect(task, &Task::failed, window, [window, title](const QString& reason) {
        CustomMessageBox::selectable(window, title, reason, QMessageBox::Critical)->show();
    });
    connect(task, &Task::succeeded, window, [window, task, title] {
        if (!task->warnings().isEmpty())
            CustomMessageBox::selectable(window, title, task->warnings().join('\n'), QMessageBox::Warning)->show();
    });
    connect(task, &Task::finished, progress, [progress, timer] {
        timer->stop();
        progress->hide();
        progress->deleteLater();
    });
    progress->refreshFromTask(task);
    progress->show();
    timer->start(150);
    QTimer::singleShot(0, task, [task] { task->start(); });
}

void MainWindow::runModalTask(Task* task)
{
    connect(task, &Task::failed,
            [this](QString reason) { CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical)->show(); });
    connect(task, &Task::succeeded, [this, task]() {
        QStringList warnings = task->warnings();
        if (warnings.count()) {
            CustomMessageBox::selectable(this, tr("Warnings"), warnings.join('\n'), QMessageBox::Warning)->show();
        }
    });
    connect(task, &Task::aborted, [this] {
        CustomMessageBox::selectable(this, tr("Task aborted"), tr("The task has been aborted by the user."), QMessageBox::Information)
            ->show();
    });
    ProgressDialog loadDialog(this);
    loadDialog.showSkipButton();
    loadDialog.execWithTask(task);
}

void MainWindow::instanceFromInstanceTask(InstanceTask* rawTask, const QString& instanceDirectory)
{
    const auto startPrism = [this](InstanceTask* raw, const QString& path) {
        auto token = std::make_shared<QString>();
        raw->reserveUpdate = [token](BaseInstance* target) {
            return InstanceCollaboration::instance().begin(ClassicInstanceAccess::session, "instance.managed-pack.update",
                {{"instance", LauncherApiModel::InstanceObject::referenceFor(target)}}, *token).isEmpty();
        };
        auto* task = APPLICATION->instances()->wrapInstanceTask(raw, path);
        connect(task, &Task::finished, task, [task, token] {
            InstanceCollaboration::instance().end(*token, task->wasSuccessful());
            if (task->wasSuccessful()) APPLICATION->instances()->saveNow();
        });
        ProgressDialog::startDownload(task, raw->name().isEmpty() ? tr("Import instance") : raw->name());
    };
    if (dynamic_cast<InstanceImportTask*>(rawTask)) {
        class ImportInteraction final : public UserInteraction {
        public:
            explicit ImportInteraction(MainWindow* owner) : owner(owner) {}
            void status(const QString& message) override { owner->statusBar()->showMessage(message); }
            void deviceCode(const QString&, const QString&, int) override {}
            std::optional<QString> input(const QString& prompt, bool secret) override {
                bool accepted = false;
                const auto value = QInputDialog::getText(owner, QObject::tr("Import instance"), prompt,
                    secret ? QLineEdit::Password : QLineEdit::Normal, {}, &accepted);
                return accepted ? std::optional<QString>(value) : std::nullopt;
            }
            std::optional<int> select(const QString& prompt, const QJsonArray& choices) override {
                QStringList labels;
                for (const auto& choice : choices) labels.append(choice.isString() ? choice.toString() : choice.toObject().value("name").toString());
                bool accepted = false;
                const auto value = QInputDialog::getItem(owner, QObject::tr("Import instance"), prompt, labels, 0, false, &accepted);
                return accepted ? std::optional<int>(labels.indexOf(value)) : std::nullopt;
            }
            MainWindow* owner;
        } interaction(this);
        LauncherApi api;
        ProgressDialog progress(this);
        progress.setWindowTitle(tr("Import instance"));
        progress.setWindowModality(Qt::NonModal);
        progress.showSkipButton();
        progress.hide();
        connect(&progress, &ProgressDialog::cancelRequested, &api, &LauncherApi::cancelCurrent);
        QTimer progressTimer;
        bool shown = false;
        connect(&progressTimer, &QTimer::timeout, &progress, [&] {
            auto* current = api.currentTask();
            if (!current || !current->isRunning()) {
                progress.hide();
                return;
            }
            progress.refreshFromTask(current);
            if (!shown) {
                shown = true;
                progress.enableBackground(tr("Import instance"));
                progress.show();
            }
        });
        progressTimer.start(100);
        const auto result = installInstanceTaskToStore(api, rawTask, {{"source","directory-pack"}}, interaction, {}, startPrism);
        progressTimer.stop();
        progress.hide();
        statusBar()->clearMessage();
        if (!result.value("ok").toBool())
            CustomMessageBox::selectable(this, tr("Import failed"), result.value("error").toString(), QMessageBox::Warning)->show();
        else {
            QStringList warnings;
            for (const auto& warning : result.value("data").toObject().value("warnings").toArray()) warnings.append(warning.toString());
            if (!warnings.isEmpty()) CustomMessageBox::selectable(this, tr("Warnings"), warnings.join('\n'), QMessageBox::Warning)->show();
        }
        return;
    }
    // The registry may have changed while the creation dialog was open. An
    // empty selection must not fall back to the first (possibly read-only) root.
    const auto& stores = APPLICATION->instanceStores()->stores();
    const auto target = InstanceStoreRegistry::normalizePath(instanceDirectory);
    if (target.isEmpty() || !InstanceCollaboration::checkDestination(target).isEmpty() ||
        std::none_of(stores.cbegin(), stores.cend(), [&](const InstanceStore& store) {
            return store.isPrism() && store.enabled && store.writable && InstanceStoreRegistry::normalizePath(store.path) == target;
        })) {
        rawTask->deleteLater();
        QMessageBox::warning(this, tr("Add instance"), tr("Select an enabled writable Prism instance directory."));
        return;
    }
    startPrism(rawTask, target);
}

void MainWindow::on_actionCopyInstance_triggered()
{
    if (!m_selectedInstance || ClassicInstanceAccess::lockedByOther(m_selectedInstance->id()))
        return;

    const QPointer<BaseInstance> source = m_selectedInstance;
    CopyInstanceDialog copyInstDlg(source, this);
    if (!copyInstDlg.exec() || !source || source.data() != m_selectedInstance ||
        APPLICATION->instances()->getInstanceById(source->id()) != source.data() || ClassicInstanceAccess::lockedByOther(source->id()))
        return;
    const auto& options = copyInstDlg.getChosenOptions();
    if (ClassicInstanceAccess::readOnly(source->id()) && (options.isUseSymLinksEnabled() || options.isUseHardLinksEnabled())) {
        QMessageBox::warning(this, tr("Copy instance"), tr("A read-only instance cannot be copied using links."));
        return;
    }
    const auto* store = APPLICATION->instanceStores()->defaultStore();
    if (!store || !InstanceCollaboration::checkDestination(store->path).isEmpty()) {
        QMessageBox::warning(this, tr("Copy instance"), tr("No enabled writable Prism instance directory is available."));
        return;
    }
    const auto destination = store->path;
    auto copyTask = new InstanceCopyTask(source, options);
    copyTask->setName(copyInstDlg.instName());
    copyTask->setGroup(copyInstDlg.instGroup());
    copyTask->setIcon(copyInstDlg.iconKey());
    unique_qobject_ptr<Task> task(APPLICATION->instances()->wrapInstanceTask(copyTask, destination));
    runModalTask(task.get());
}

void MainWindow::addInstance(const QString& url, const QMap<QString, QString>& extra_info)
{
    QString groupName;
    do {
        QObject* obj = sender();
        if (!obj)
            break;
        QAction* action = qobject_cast<QAction*>(obj);
        if (!action)
            break;
        auto map = action->data().toMap();
        if (!map.contains("group"))
            break;
        groupName = map["group"].toString();
    } while (0);

    if (groupName.isEmpty()) {
        groupName = APPLICATION->settings()->get("LastUsedGroupForNewInstance").toString();
    }

    auto* newInstDlg = new NewInstanceDialog(groupName, url, extra_info, this);
    if (!newInstDlg->exec()) {
        newInstDlg->deleteLater();
        return;
    }

    APPLICATION->settings()->set("LastUsedGroupForNewInstance", newInstDlg->instGroup());

    InstanceTask* creationTask = newInstDlg->extractTask();
    if (creationTask) {
        // Provider tasks use widgets from the creation dialog for trust and version prompts.
        connect(creationTask, &QObject::destroyed, newInstDlg, &QObject::deleteLater);
        instanceFromInstanceTask(creationTask, newInstDlg->targetStorePath());
    } else {
        newInstDlg->deleteLater();
    }
}

void MainWindow::on_actionAddInstance_triggered()
{
    addInstance();
}

void MainWindow::processURLs(QList<QUrl> urls)
{
    // NOTE: This loop only processes one dropped file!
    for (auto& url : urls) {
        qDebug() << "Processing" << url;

        // The isLocalFile() check below doesn't work as intended without an explicit scheme.
        if (url.scheme().isEmpty())
            url.setScheme("file");

        ModPlatform::IndexedVersion version;
        QMap<QString, QString> extra_info;
        QUrl local_url;
        if (!url.isLocalFile()) {  // download the remote resource and identify
            if (url.scheme() == "modrinth") {
                const auto packId = ModrinthAPI::getModpackIdFromUrl(url);
                if (packId.isEmpty()) {
                    QMessageBox::critical(this, tr("Error"), tr("Unsupported Modrinth link. Use modrinth://modpack/<project>."));
                } else {
                    extra_info.insert("pack_id", packId);
                    addInstance(url.toString(), extra_info);
                }
                continue;
            }
            QUrl dl_url;
            if (url.scheme() == "curseforge") {
                // need to find the download link for the modpack / resource
                // format of url curseforge://install?addonId=IDHERE&fileId=IDHERE
                QUrlQuery query(url);

                if (query.allQueryItemValues("addonId").isEmpty() || query.allQueryItemValues("fileId").isEmpty()) {
                    qDebug() << "Invalid curseforge link:" << url;
                    continue;
                }

                auto addonId = query.allQueryItemValues("addonId")[0];
                auto fileId = query.allQueryItemValues("fileId")[0];

                extra_info.insert("pack_id", addonId);
                extra_info.insert("pack_version_id", fileId);

                auto api = FlameAPI();
                auto [job, array] = api.getFile(addonId, fileId);

                connect(job.get(), &Task::failed, this,
                        [this](QString reason) { CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical)->show(); });
                connect(job.get(), &Task::succeeded, this, [this, array, addonId, fileId, &dl_url, &version] {
                    qDebug() << "Returned CFURL Json:\n" << array->toStdString().c_str();
                    auto doc = Json::requireDocument(*array);
                    auto data = doc.object()["data"].toObject();
                    // No way to find out if it's a mod or a modpack before here
                    // And also we need to check if it ends with .zip, instead of any better way
                    version = FlameMod::loadIndexedPackVersion(data);
                    auto fileName = version.fileName;

                    // Have to use ensureString then use QUrl to get proper url encoding
                    dl_url = QUrl(version.downloadUrl);
                    if (!dl_url.isValid()) {
                        CustomMessageBox::selectable(
                            this, tr("Error"),
                            tr("The modpack, mod, or resource %1 is blocked for third-parties! Please download it manually.").arg(fileName),
                            QMessageBox::Critical)
                            ->show();
                        return;
                    }

                    QFileInfo dl_file(dl_url.fileName());
                });

                {  // drop stack
                    ProgressDialog dlUrlDialod(this);
                    dlUrlDialod.showSkipButton();
                    dlUrlDialod.execWithTask(job.get());
                }

            } else if (url.scheme() == BuildConfig.LAUNCHER_APP_BINARY_NAME) {
                QVariantMap receivedData;
                const QUrlQuery query(url.query());
                const auto items = query.queryItems();
                for (auto it = items.begin(), end = items.end(); it != end; ++it)
                    receivedData.insert(it->first, it->second);
                emit APPLICATION->oauthReplyRecieved(receivedData);
                continue;
            } else {
                dl_url = url;
            }

            if (!dl_url.isValid()) {
                continue;  // no valid url to download this resource
            }

            const QString path = dl_url.host() + '/' + dl_url.path();
            auto entry = APPLICATION->metacache()->resolveEntry("general", path);
            entry->setStale(true);
            auto dl_job = unique_qobject_ptr<NetJob>(new NetJob(tr("Modpack download"), APPLICATION->network()));
            dl_job->addNetAction(Net::ApiRequest::makeCached(dl_url, entry));
            auto archivePath = entry->getFullPath();

            bool dl_success = false;
            connect(dl_job.get(), &Task::failed, this,
                    [this](QString reason) { CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical)->show(); });
            connect(dl_job.get(), &Task::succeeded, this, [&dl_success] { dl_success = true; });

            {  // drop stack
                ProgressDialog dlUrlDialod(this);
                dlUrlDialod.showSkipButton();
                dlUrlDialod.execWithTask(dl_job.get());
            }

            if (!dl_success) {
                continue;  // no local file to identify
            }
            local_url = QUrl::fromLocalFile(archivePath);

        } else {
            local_url = url;
        }

        auto localFileName = QDir::toNativeSeparators(local_url.toLocalFile());
        QFileInfo localFileInfo(localFileName);

        auto type = ResourceUtils::identify(localFileInfo);

        if (ModPlatform::ResourceTypeUtils::VALID_RESOURCES.count(type) == 0) {  // probably instance/modpack
            addInstance(localFileName, extra_info);
            continue;
        }

        if (APPLICATION->instances()->count() <= 0) {
            CustomMessageBox::selectable(this, tr("No instance!"),
                                         tr("No instance available to add the resource to.\nPlease create a new instance before "
                                            "attempting to install this resource again."),
                                         QMessageBox::Critical)
                ->show();
            continue;
        }
        ImportResourceDialog dlg(localFileName, type, this);

        if (dlg.exec() != QDialog::Accepted)
            continue;

        qDebug() << "Adding resource" << localFileName << "to" << dlg.selectedInstanceKey;

        if (ClassicInstanceAccess::locked(dlg.selectedInstanceKey)) {
            QMessageBox::warning(this, tr("Instance locked"), tr("The instance directory is read-only or another session has locked this instance."));
            continue;
        }
        auto inst = APPLICATION->instances()->getInstanceById(dlg.selectedInstanceKey);
        auto minecraftInst = dynamic_cast<MinecraftInstance*>(inst);
        if (!minecraftInst) {
            qWarning() << "Selected instance is not a Minecraft instance, ignoring resource import for" << localFileName;
            continue;
        }

        switch (type) {
            case ModPlatform::ResourceType::ResourcePack:
                minecraftInst->resourcePackList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::TexturePack:
                minecraftInst->texturePackList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::DataPack:
                qWarning() << "Importing of Data Packs not supported at this time. Ignoring" << localFileName;
                break;
            case ModPlatform::ResourceType::Mod:
                minecraftInst->loaderModList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::ShaderPack:
                minecraftInst->shaderPackList()->installResourceWithFlameMetadata(localFileName, version);
                break;
            case ModPlatform::ResourceType::World:
                minecraftInst->worldList()->installWorld(localFileInfo);
                break;
            case ModPlatform::ResourceType::Unknown:
            default:
                qDebug() << "Can't Identify" << localFileName << "Ignoring it.";
                break;
        }
    }
}

void MainWindow::on_actionREDDIT_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.SUBREDDIT_URL));
}

void MainWindow::on_actionDISCORD_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.DISCORD_URL));
}

void MainWindow::on_actionMATRIX_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.MATRIX_URL));
}

void MainWindow::on_actionChangeInstIcon_triggered()
{
    if (!m_selectedInstance)
        return;

    const auto id = m_selectedInstance->id();
    if (ClassicInstanceAccess::locked(id)) return;
    IconPickerDialog dlg(this);
    dlg.execWithSelection(m_selectedInstance->iconKey());
    if (dlg.result() == QDialog::Accepted && m_selectedInstance && m_selectedInstance->id() == id && !ClassicInstanceAccess::locked(id)) {
        m_selectedInstance->setIconKey(dlg.selectedIconKey);
        updateInstanceToolIcon(dlg.selectedIconKey);
    }
}

void MainWindow::iconUpdated(QString icon)
{
    if (icon == m_currentInstIcon) {
        updateInstanceToolIcon(icon);
    }
}

void MainWindow::updateInstanceToolIcon(QString new_icon)
{
    m_currentInstIcon = new_icon;
    auto icon = APPLICATION->icons()->getInstanceIcon(m_selectedInstance, m_currentInstIcon);
    ui->actionChangeInstIcon->setIcon(icon);
    changeIconButton->setIcon(icon);
}

void MainWindow::setSelectedInstanceById(const QString& id)
{
    if (id.isNull())
        return;
    const QModelIndex index = APPLICATION->instances()->getInstanceIndexById(id);
    if (index.isValid()) {
        QModelIndex selectionIndex = proxymodel->mapFromSource(index);
        view->selectionModel()->setCurrentIndex(selectionIndex, QItemSelectionModel::ClearAndSelect);
        updateStatusCenter();
    }
}

void MainWindow::on_actionChangeInstGroup_triggered()
{
    auto* list = APPLICATION->instances();
    QJsonArray targets;
    for (const auto& index : view->selectionModel()->selectedIndexes()) {
        auto* instance = list->getInstanceById(index.data(InstanceList::InstanceIDRole).toString());
        if (!instance) return;
        targets.append(LauncherApiModel::InstanceObject::referenceFor(instance));
    }
    if (targets.isEmpty()) return;
    QStringList groups = list->getGroups();
    groups.removeAll(QString());
    groups.prepend("");
    const auto src = list->getInstanceGroup(view->selectionModel()->selectedIndexes().first().data(InstanceList::InstanceIDRole).toString());
    const auto prompt = targets.size() == 1 ? tr("Enter a new group name.")
        : tr("Move %1 instances to a group. Leave blank to ungroup.").arg(targets.size());
    bool ok = false;
    const auto dst = QInputDialog::getItem(this, tr("Group name"), prompt, groups, groups.indexOf(src), true, &ok);
    if (!ok) return;
    const auto result = LauncherApiModel::groupInstances(ClassicInstanceAccess::session, targets, dst);
    if (!result.value("ok").toBool())
        QMessageBox::warning(this, tr("Group name"), result.value("error").toString());
}

bool MainWindow::groupWritable(const QString& group)
{
    auto* list = APPLICATION->instances();
    for (int i = 0; i < list->count(); ++i) {
        const auto id = list->at(i)->id();
        if (list->getInstanceGroup(id) == group && ClassicInstanceAccess::locked(id)) {
            QMessageBox::warning(this, tr("Instance locked"), tr("This group contains a read-only instance or an instance locked by another session."));
            return false;
        }
    }
    return true;
}

void MainWindow::deleteGroup(QString group)
{
    Q_ASSERT(!group.isEmpty());

    const int reply = QMessageBox::question(this, tr("Delete group"), tr("Are you sure you want to delete the group '%1'?").arg(group),
                                            QMessageBox::Yes | QMessageBox::No);
    if (reply == QMessageBox::Yes && groupWritable(group))
        APPLICATION->instances()->deleteGroup(group);
}

void MainWindow::renameGroup(QString group)
{
    Q_ASSERT(!group.isEmpty());

    QString name = QInputDialog::getText(this, tr("Rename group"), tr("Enter a new group name."), QLineEdit::Normal, group);
    name = name.simplified();
    if (name.isNull() || name == group)
        return;

    const bool empty = name.isEmpty();
    const bool duplicate = APPLICATION->instances()->getGroups().contains(name, Qt::CaseInsensitive) && group.toLower() != name.toLower();

    if (empty || duplicate) {
        QMessageBox::warning(this, tr("Cannot rename group"), empty ? tr("Cannot set empty name.") : tr("Group already exists. :/"));
        return;
    }

    if (groupWritable(group))
        APPLICATION->instances()->renameGroup(group, name);
}

void MainWindow::undoTrashInstance()
{
    if (!APPLICATION->instances()->undoTrashInstance())
        QMessageBox::warning(
            this, tr("Failed to undo trashing instance"),
            tr("Some instances and shortcuts could not be restored.\nPlease check your trashbin to manually restore them."));
    ui->actionUndoTrashInstance->setEnabled(APPLICATION->instances()->trashedSomething());
}

void MainWindow::on_actionViewLauncherRootFolder_triggered()
{
    DesktopServices::openPath(".");
}

void MainWindow::on_actionViewInstanceFolder_triggered()
{
    QString str = APPLICATION->settings()->get("InstanceDir").toString();
    DesktopServices::openPath(str);
}

void MainWindow::on_actionViewCentralModsFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->settings()->get("CentralModsDir").toString(), true);
}

void MainWindow::on_actionViewSkinsFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->settings()->get("SkinsDir").toString(), true);
}

void MainWindow::on_actionViewIconThemeFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->themeManager()->getIconThemesFolder().path(), true);
}

void MainWindow::on_actionViewWidgetThemeFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->themeManager()->getApplicationThemesFolder().path(), true);
}

void MainWindow::on_actionViewCatPackFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->themeManager()->getCatPacksFolder().path(), true);
}

void MainWindow::on_actionViewIconsFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->icons()->getDirectory(), true);
}

void MainWindow::on_actionViewLogsFolder_triggered()
{
    DesktopServices::openPath("logs", true);
}

void MainWindow::on_actionViewJavaFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->javaPath(), true);
}

void MainWindow::on_actionViewTemplateFolder_triggered()
{
    DesktopServices::openPath(APPLICATION->settings()->get("TemplateDir").toString(), true);
}

void MainWindow::refreshInstances()
{
    APPLICATION->instances()->loadList();
}

void MainWindow::checkForUpdates()
{
    if (APPLICATION->updaterEnabled()) {
        APPLICATION->triggerUpdateCheck();
    } else {
        qWarning() << "Updater not set up. Cannot check for updates.";
    }
}

void MainWindow::manageUpdateBackups(bool prompt)
{
    auto backups = launcherUpdateBackups(prompt).value("backups").toArray();
    if (backups.isEmpty()) {
        if (!prompt)
            QMessageBox::information(this, tr("Update backups"), tr("No update backups are available for this installation."));
        return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Update backups"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* tree = new QTreeWidget(&dialog);
    tree->setRootIsDecorated(false);
    tree->setHeaderLabels({ tr("Backup"), tr("Modified"), tr("Size") });
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    layout->addWidget(tree);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* reveal = buttons->addButton(tr("Open folder"), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(tr("Delete selected"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    auto populate = [&] {
        tree->clear();
        for (const auto& value : backups) {
            const auto backup = value.toObject();
            auto name = backup.value("path").toString();
            if (backup.value("latest").toBool()) name += tr(" (most recent)");
            if (!backup.value("removable").toBool()) name += tr(" (review files)");
            const auto date = QDateTime::fromString(backup.value("modified").toString(), Qt::ISODate).toLocalTime();
            const auto bytes = backup.value("bytes");
            auto* item = new QTreeWidgetItem(tree, { name, QLocale().toString(date, QLocale::ShortFormat),
                                                      bytes.isNull() ? tr("Unknown") : QLocale().formattedDataSize(bytes.toInteger()) });
            item->setToolTip(0, name);
            item->setData(0, Qt::UserRole, backup.toVariantMap());
            if (backup.value("removable").toBool())
                item->setCheckState(0, Qt::Unchecked);
        }
        remove->setEnabled(false);
        remove->setText(tr("Delete selected"));
        reveal->setEnabled(false);
    };
    connect(tree, &QTreeWidget::itemChanged, &dialog, [&] {
        qint64 total = 0;
        int count = 0;
        for (int index = 0; index < tree->topLevelItemCount(); ++index) {
            const auto* item = tree->topLevelItem(index);
            if (item->checkState(0) != Qt::Checked) continue;
            ++count;
            total += item->data(0, Qt::UserRole).toMap().value("bytes").toLongLong();
        }
        remove->setEnabled(count > 0);
        remove->setText(count ? tr("Delete selected (%1, %2)").arg(count).arg(QLocale().formattedDataSize(total))
                              : tr("Delete selected"));
    });
    connect(tree, &QTreeWidget::itemSelectionChanged, &dialog, [&] { reveal->setEnabled(tree->currentItem() != nullptr); });
    connect(reveal, &QPushButton::clicked, &dialog, [&] {
        if (const auto* item = tree->currentItem())
            DesktopServices::openPath(item->data(0, Qt::UserRole).toMap().value("path").toString());
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        QJsonArray ids;
        bool latest = false;
        for (int index = 0; index < tree->topLevelItemCount(); ++index) {
            const auto* item = tree->topLevelItem(index);
            if (item->checkState(0) != Qt::Checked) continue;
            const auto backup = item->data(0, Qt::UserRole).toMap();
            ids.append(backup.value("id").toString());
            latest |= backup.value("latest").toBool();
        }
        auto message = tr("Permanently delete the selected update backups?");
        if (latest) message += '\n' + tr("Your selection includes the most recent rollback copy.");
        if (QMessageBox::question(&dialog, dialog.windowTitle(), message, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Yes)
            return;
        const auto result = removeLauncherUpdateBackups(ids);
        const auto failed = result.value("data").toObject().value("failed").toArray();
        if (!result.value("ok").toBool() || !failed.isEmpty()) {
            QStringList names;
            for (const auto& id : failed) names.append(id.toString());
            const auto error = result.value("error").toString();
            QMessageBox::warning(&dialog, dialog.windowTitle(), error.isEmpty() ? tr("Could not remove: %1").arg(names.join(", ")) : error);
        }
        backups = launcherUpdateBackups().value("backups").toArray();
        populate();
        if (backups.isEmpty()) dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    populate();
    dialog.resize(720, 350);
    dialog.exec();
}

void MainWindow::on_actionSettings_triggered()
{
    APPLICATION->ShowGlobalSettings(this, "global-settings");
}

void MainWindow::globalSettingsClosed()
{
    // FIXME: quick HACK to make this work. improve, optimize.
    APPLICATION->instances()->loadList();
    proxymodel->invalidate();
    proxymodel->sort(0);
    updateMainToolBar();
    updateInstanceLock();
    updateThemeMenu();
    updateStatusCenter();
    updateMultiplayerFeatureVisibility();

    updateInstanceToolbarWidth();

    ui->actionToggleStatusBar->setChecked(APPLICATION->settings()->get("StatusBarVisible").toBool());
    ui->newsToolBar->setVisible(APPLICATION->settings()->get("ShowNewsBar").toBool());
    updateCatState();

    // This needs to be done to prevent UI elements disappearing in the event the config is changed
    // but Prism Launcher exits abnormally, causing the window state to never be saved:
    APPLICATION->settings()->set("MainWindowState", QString::fromUtf8(saveState().toBase64()));
    update();
}

void MainWindow::on_actionEditInstance_triggered()
{
    editInstance(m_selectedInstance);
}

void MainWindow::editInstance(BaseInstance* instance)
{
    if (!instance)
        return;

    if (ClassicInstanceAccess::locked(instance->id())) return;
    if (instance->canEdit()) {
        APPLICATION->showInstanceWindow(instance);
    } else {
        CustomMessageBox::selectable(this, tr("Instance not editable"),
                                     tr("This instance is not editable. It may be broken, invalid, or too old. Check logs for details."),
                                     QMessageBox::Critical)
            ->show();
    }
}

void MainWindow::on_actionVerifyAssets_triggered()
{
    if (!m_selectedInstance || ClassicInstanceAccess::locked(m_selectedInstance->id()))
        return;

    auto* mcInst = dynamic_cast<MinecraftInstance*>(m_selectedInstance);
    if (!mcInst) {
        CustomMessageBox::selectable(this, tr("Unsupported"), tr("Asset integrity checks are only available for Minecraft instances."),
                                     QMessageBox::Warning)
            ->show();
        return;
    }

    ClassicInstanceAccess::ModalWrite access(mcInst->id());
    if (!access) return;
    auto* instSettings = mcInst->settings();
    const bool hadOverride = instSettings->get("OverrideAssetVerification").toBool();
    const int savedMode = instSettings->get("AssetVerificationMode").toInt();

    instSettings->set("OverrideAssetVerification", true);
    instSettings->set("AssetVerificationMode", static_cast<int>(AssetVerificationMode::AlwaysVerify));

    unique_qobject_ptr<Task> task(new AssetUpdateTask(mcInst, true));
    ProgressDialog dlg(this);
    dlg.showSkipButton();
    const int result = dlg.execWithTask(task.get());

    instSettings->set("OverrideAssetVerification", hadOverride);
    if (hadOverride)
        instSettings->set("AssetVerificationMode", savedMode);
    else
        instSettings->reset("AssetVerificationMode");

    if (result == QDialog::Accepted)
        QMessageBox::information(this, tr("Integrity check complete"), tr("Missing or corrupted asset files were repaired."));
}

void MainWindow::on_actionManageAccounts_triggered()
{
    APPLICATION->ShowGlobalSettings(this, "accounts");
}

void MainWindow::on_actionTerracottaOnline_triggered()
{
    static TerracottaOnlinePanel* panel = nullptr;
    if (!panel) {
        // Don't set parent to make it a truly independent window that won't stay on top
        panel = new TerracottaOnlinePanel(nullptr);
    }
    panel->show();
    panel->raise();
    panel->activateWindow();
}

void MainWindow::on_actionYukariConnectOnline_triggered()
{
    static YukariConnectOnlinePanel* panel = nullptr;
    if (!panel) {
        // Don't set parent to make it a truly independent window that won't stay on top
        panel = new YukariConnectOnlinePanel(nullptr);
    }
    panel->show();
    panel->raise();
    panel->activateWindow();
}

void MainWindow::on_actionAria2Monitor_triggered()
{
    static Aria2MonitorPanel* panel = nullptr;
    if (!panel) {
        panel = new Aria2MonitorPanel(nullptr);
    }
    panel->show();
    panel->raise();
    panel->activateWindow();
}

void MainWindow::on_actionReportBug_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.BUG_TRACKER_URL));
}

void MainWindow::on_actionClearMetadata_triggered()
{
    // This if contains side effects!
    if (!APPLICATION->metacache()->evictAll()) {
        CustomMessageBox::selectable(this, tr("Error"),
                                     tr("Metadata cache clear Failed!\nTo clear the metadata cache manually, press Folders -> View "
                                        "Launcher Root Folder, and after closing the launcher delete the folder named \"meta\"\n"),
                                     QMessageBox::Warning)
            ->show();
    }

    APPLICATION->metacache()->SaveNow();
}

#ifdef Q_OS_MAC
void MainWindow::on_actionAddToPATH_triggered()
{
    auto binaryPath = APPLICATION->applicationFilePath();
    auto targetPath = QString("/usr/local/bin/%1").arg(BuildConfig.LAUNCHER_APP_BINARY_NAME);
    qDebug() << "Symlinking" << binaryPath << "to" << targetPath;

    QStringList args;
    args << "-e";
    args << QString("do shell script \"mkdir -p /usr/local/bin && ln -sf '%1' '%2'\" with administrator privileges")
                .arg(binaryPath, targetPath);
    auto outcome = QProcess::execute("/usr/bin/osascript", args);
    if (!outcome) {
        QMessageBox::information(this, tr("Successfully added %1 to PATH").arg(BuildConfig.LAUNCHER_DISPLAYNAME),
                                 tr("%1 was successfully added to your PATH. You can now start it by running `%2`.")
                                     .arg(BuildConfig.LAUNCHER_DISPLAYNAME, BuildConfig.LAUNCHER_APP_BINARY_NAME));
    } else {
        QMessageBox::critical(this, tr("Failed to add %1 to PATH").arg(BuildConfig.LAUNCHER_DISPLAYNAME),
                              tr("An error occurred while trying to add %1 to PATH").arg(BuildConfig.LAUNCHER_DISPLAYNAME));
    }
}
#endif

void MainWindow::on_actionOpenWiki_triggered()
{
    DesktopServices::openUrl(QUrl(BuildConfig.HELP_URL.arg("")));
}

void MainWindow::on_actionMoreNews_triggered()
{
    auto entries = m_newsChecker->getNewsEntries();
    NewsDialog news_dialog(entries, this);
    news_dialog.exec();
}

void MainWindow::newsButtonClicked()
{
    auto entries = m_newsChecker->getNewsEntries();
    NewsDialog news_dialog(entries, this);
    news_dialog.toggleArticleList();
    news_dialog.exec();
}

void MainWindow::onCatChanged(int)
{
    updateCatState();
}

void MainWindow::on_actionAbout_triggered()
{
    AboutDialog dialog(this);
    dialog.exec();
}

void MainWindow::on_actionDeleteInstance_triggered()
{
    if (!m_selectedInstance || ClassicInstanceAccess::locked(m_selectedInstance->id())) {
        return;
    }

    if (m_selectedInstance->isRunning()) {
        CustomMessageBox::selectable(this, tr("Cannot Delete Running Instance"),
                                     tr("The selected instance is currently running and cannot be deleted. Please stop the instance before "
                                        "attempting to delete it."),
                                     QMessageBox::Warning, QMessageBox::Ok)
            ->exec();
        return;
    }
    auto id = m_selectedInstance->id();

    QString shortcutStr;
    auto shortcuts = m_selectedInstance->shortcuts();
    if (!shortcuts.isEmpty())
        shortcutStr = tr(" and its %n registered shortcut(s)", "", shortcuts.size());
    auto response = CustomMessageBox::selectable(this, tr("Confirm Deletion"),
                                                 tr("You are about to delete \"%1\"%2.\n"
                                                    "This may be permanent and will completely delete the instance.\n\n"
                                                    "Are you sure?")
                                                     .arg(m_selectedInstance->name(), shortcutStr),
                                                 QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                        ->exec();

    if (response != QMessageBox::Yes)
        return;

    if (!checkLinkedInstances(id, this, tr("Deleting")))
        return;

    if (ClassicInstanceAccess::locked(id)) return;
    if (APPLICATION->instances()->trashInstance(id)) {
        ui->actionUndoTrashInstance->setEnabled(APPLICATION->instances()->trashedSomething());
    } else {
        APPLICATION->instances()->deleteInstance(id);
    }
    APPLICATION->settings()->set("SelectedInstance", QString());
    selectionBad();
}

void MainWindow::on_actionExportInstanceZip_triggered()
{
    if (m_selectedInstance) {
        ExportInstanceDialog dlg(m_selectedInstance, this);
        dlg.exec();
    }
}

void MainWindow::on_actionExportInstanceMrPack_triggered()
{
    if (m_selectedInstance) {
        auto instance = dynamic_cast<MinecraftInstance*>(m_selectedInstance);
        if (instance != nullptr) {
            ExportPackDialog dlg(instance, this);
            dlg.exec();
        }
    }
}

void MainWindow::on_actionExportInstanceFlamePack_triggered()
{
    if (m_selectedInstance) {
        auto instance = dynamic_cast<MinecraftInstance*>(m_selectedInstance);
        if (instance) {
            if (auto cmp = instance->getPackProfile()->getComponent("net.minecraft");
                cmp && cmp->getVersionFile() && cmp->getVersionFile()->type == "snapshot") {
                QMessageBox msgBox(this);
                msgBox.setText("Snapshots are currently not supported by CurseForge modpacks.");
                msgBox.exec();
                return;
            }
            ExportPackDialog dlg(instance, this, ModPlatform::ResourceProvider::FLAME);
            dlg.exec();
        }
    }
}

void MainWindow::on_actionRenameInstance_triggered()
{
    if (!m_selectedInstance || !m_selectedInstance->canEdit() || ClassicInstanceAccess::locked(m_selectedInstance->id()))
        return;
    if (m_nameLabel->isVisible())
        m_nameLabel->setFocus(Qt::ShortcutFocusReason);
    else
        view->edit(view->currentIndex());
}

void MainWindow::commitInstanceName(const QString& before, QString after)
{
    // Match the list delegate's single-line, 128-character name policy.
    after.replace(QLatin1Char('\r'), QLatin1Char(' '));
    after.replace(QLatin1Char('\n'), QLatin1Char(' '));
    after = after.trimmed();
    after.truncate(128);
    if (!after.isEmpty() && after.back().isHighSurrogate())
        after.chop(1);
    after = after.trimmed();
    if (after.isEmpty()) {
        statusBar()->showMessage(tr("Cannot set empty name."), 5000);
        return;
    }
    if (!m_selectedInstance || before == after)
        return;

    auto* instance = m_selectedInstance;
    const auto id = instance->id();
    auto* instances = APPLICATION->instances();
    ClassicInstanceAccess::ModalWrite access(id);
    // Acquiring a lock broadcasts synchronously. Recheck the binding before writing.
    if (instance != m_selectedInstance || instances->getInstanceById(id) != instance)
        return;
    const auto index = instances->getInstanceIndexById(id);
    if (!access || ClassicInstanceAccess::locked(id) || !instance->canEdit() || instance->name() != before ||
        !index.isValid() || !instances->setData(index, after, Qt::EditRole)) {
        m_nameLabel->setText(instance->name());
        statusBar()->showMessage(tr("Could not rename the instance. Check its name and lock status."), 6000);
        return;
    }
    if (instances->getInstanceById(id) != instance)
        return;
    instance->saveNow();
    if (m_selectedInstance == instance) {
        m_nameLabel->setText(instance->name());
        handleInstanceRename(before, instance->name());
    }
}

void MainWindow::handleInstanceRename(const QString& before, const QString& after)
{
    if (!m_selectedInstance || ClassicInstanceAccess::locked(m_selectedInstance->id()))
        return;
    const auto oldID = m_selectedInstance->id();
    ClassicInstanceAccess::ModalWrite access(oldID);
    if (!access || !m_selectedInstance || m_selectedInstance->id() != oldID)
        return;
    if (auto newRoot = askToUpdateInstanceDirName(m_selectedInstance, before, after, this); !newRoot.isEmpty()) {
        auto newID = QFileInfo(newRoot).fileName();
        QString origGroup(APPLICATION->instances()->getInstanceGroup(oldID));
        bool syncGroup = origGroup != GroupId() && oldID != newID;
        if (syncGroup)
            APPLICATION->instances()->setInstanceGroup(oldID, GroupId());

        refreshInstances();
        setSelectedInstanceById(newID);

        if (syncGroup)
            APPLICATION->instances()->setInstanceGroup(newID, origGroup);
    }
}

void MainWindow::on_actionViewSelectedInstFolder_triggered()
{
    if (m_selectedInstance) {
        QString str = m_selectedInstance->instanceRoot();
        DesktopServices::openPath(QFileInfo(str));
    }
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (ProgressDialog::downloadsActive()) {
        event->ignore();
        statusBar()->showMessage(tr("Finish or cancel active downloads before closing."), 5000);
        return;
    }
    m_nameLabel->cancelEditing();
    // Save the window state and geometry.
    APPLICATION->settings()->set("MainWindowState", QString::fromUtf8(saveState().toBase64()));
    APPLICATION->settings()->set("MainWindowGeometry", QString::fromUtf8(saveGeometry().toBase64()));
    InstanceCollaboration::instance().disconnectSession(ClassicInstanceAccess::session);
    instanceToolbarSetting->set(QString::fromUtf8(ui->instanceToolBar->getVisibilityState().toBase64()));
    if (m_serverToolBar && serverToolbarSetting) {
        serverToolbarSetting->set(QString::fromUtf8(m_serverToolBar->getVisibilityState().toBase64()));
    }

    // Stop YukariConnect server if setting is enabled
    if (YukariConnect::instance().getStopOnClose()) {
        YukariConnect::instance().shutdownAndWait();
    }

    // Stop Terracotta server if setting is enabled
    if (Terracotta::instance().getStopOnClose()) {
        Terracotta::instance().shutdownAndWait();
    }

    event->accept();
    emit isClosing();
}

void MainWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        retranslateUi();
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::instanceActivated(QModelIndex index)
{
    if (!index.isValid())
        return;
    QString id = index.data(InstanceList::InstanceIDRole).toString();
    BaseInstance* inst = APPLICATION->instances()->getInstanceById(id);
    if (!inst)
        return;

    if (APPLICATION->settings()->get("EditInstanceOnDoubleClick").toBool()) {
        editInstance(inst);
        return;
    }
    activateInstance(inst);
}

void MainWindow::on_actionLaunchInstance_triggered()
{
    if (m_selectedInstance && !ClassicInstanceAccess::locked(m_selectedInstance->id()) && !m_selectedInstance->isRunning()) {
        APPLICATION->launch(m_selectedInstance);
    }
}

void MainWindow::activateInstance(BaseInstance* instance)
{
    if (instance && !ClassicInstanceAccess::locked(instance->id()))
        APPLICATION->launch(instance);
}

void MainWindow::on_actionKillInstance_triggered()
{
    if (m_selectedInstance && m_selectedInstance->isRunning()) {
        APPLICATION->kill(m_selectedInstance);
    }
}

void MainWindow::on_actionCreateInstanceShortcut_triggered()
{
    if (!m_selectedInstance)
        return;

    CreateShortcutDialog shortcutDlg(m_selectedInstance, this);
    const auto id = m_selectedInstance->id();
    if (!shortcutDlg.exec() || ClassicInstanceAccess::locked(id))
        return;
    shortcutDlg.createShortcut();
}

void MainWindow::taskEnd()
{
    QObject* sender = QObject::sender();
    if (sender == m_versionLoadTask)
        m_versionLoadTask = NULL;

    sender->deleteLater();
}

void MainWindow::startTask(Task* task)
{
    connect(task, &Task::succeeded, this, &MainWindow::taskEnd);
    connect(task, &Task::failed, this, &MainWindow::taskEnd);
    task->start();
}

void MainWindow::instanceChanged(const QModelIndex& current, [[maybe_unused]] const QModelIndex& previous)
{
    if (!current.isValid()) {
        APPLICATION->settings()->set("SelectedInstance", QString());
        selectionBad();
        return;
    }
    if (m_selectedInstance) {
        disconnect(m_selectedInstance, &BaseInstance::runningStatusChanged, this, &MainWindow::refreshCurrentInstance);
        disconnect(m_selectedInstance, &BaseInstance::profilerChanged, this, &MainWindow::refreshCurrentInstance);
    }
    QString id = current.data(InstanceList::InstanceIDRole).toString();
    auto* selected = APPLICATION->instances()->getInstanceById(id);
    if (selected != m_selectedInstance)
        m_nameLabel->cancelEditing();
    m_selectedInstance = selected;
    if (m_selectedInstance) {
        ui->instanceToolBar->setEnabled(true);
        setInstanceActionsEnabled(true);

        ui->actionKillInstance->setEnabled(m_selectedInstance->isRunning());
        ui->actionExportInstance->setEnabled(m_selectedInstance->canExport());
        m_nameLabel->setText(m_selectedInstance->name());
        m_statusLeft->setText(m_selectedInstance->getStatusbarDescription());
        updateStatusCenter();
        updateInstanceToolIcon(m_selectedInstance->iconKey());

        APPLICATION->settings()->set("SelectedInstance", m_selectedInstance->id());
        if (m_serverPreviewWidget) {
            m_serverPreviewWidget->setInstance(m_selectedInstance);
        }

        connect(m_selectedInstance, &BaseInstance::runningStatusChanged, this, &MainWindow::refreshCurrentInstance);
        connect(m_selectedInstance, &BaseInstance::profilerChanged, this, &MainWindow::refreshCurrentInstance);
    } else {
        APPLICATION->settings()->set("SelectedInstance", QString());
        selectionBad();
        return;
    }
}

void MainWindow::instanceSelectRequest(QString id)
{
    setSelectedInstanceById(id);
}

void MainWindow::instanceDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight)
{
    auto current = view->selectionModel()->currentIndex();
    QItemSelection test(topLeft, bottomRight);
    if (test.contains(current)) {
        instanceChanged(current, current);
    }
}

void MainWindow::selectionBad()
{
    // start by reseting everything...
    m_nameLabel->cancelEditing();
    m_selectedInstance = nullptr;
    m_statusLeft->setText(tr("No instance selected"));

    statusBar()->clearMessage();
    ui->instanceToolBar->setEnabled(false);
    setInstanceActionsEnabled(false);
    updateLaunchButton();
    m_nameLabel->setText(tr("No Instance Selected"));
    updateInstanceToolIcon("grass");
    if (m_serverPreviewWidget) {
        m_serverPreviewWidget->setInstance(nullptr);
    }

    // ...and then see if we can enable the previously selected instance
    setSelectedInstanceById(APPLICATION->settings()->get("SelectedInstance").toString());
}

void MainWindow::checkInstancePathForProblems()
{
    QString instanceFolder = APPLICATION->settings()->get("InstanceDir").toString();
    if (FS::checkProblemticPathJava(QDir(instanceFolder))) {
        QMessageBox warning(this);
        warning.setText(tr("Your instance folder contains \'!\' and this is known to cause Java problems!"));
        warning.setInformativeText(tr("You have now two options: <br/>"
                                      " - change the instance folder in the settings <br/>"
                                      " - move this installation of %1 to a different folder")
                                       .arg(BuildConfig.LAUNCHER_DISPLAYNAME));
        warning.setDefaultButton(QMessageBox::Ok);
        warning.exec();
    }
    auto tempFolderText =
        tr("This is a problem: <br/>"
           " - The launcher will likely be deleted without warning by the operating system <br/>"
           " - close the launcher now and extract it to a real location, not a temporary folder");
    QString pathfoldername = QDir(instanceFolder).absolutePath();
    if (pathfoldername.contains("Rar$", Qt::CaseInsensitive)) {
        QMessageBox warning(this);
        warning.setText(tr("Your instance folder contains \'Rar$\' - that means you haven't extracted the launcher archive!"));
        warning.setInformativeText(tempFolderText);
        warning.setDefaultButton(QMessageBox::Ok);
        warning.exec();
    } else if (pathfoldername.startsWith(QDir::tempPath()) || pathfoldername.contains("/TempState/")) {
        QMessageBox warning(this);
        warning.setText(tr("Your instance folder is in a temporary folder: \'%1\'!").arg(QDir::tempPath()));
        warning.setInformativeText(tempFolderText);
        warning.setDefaultButton(QMessageBox::Ok);
        warning.exec();
    }
}

void MainWindow::updateStatusCenter()
{
    m_statusCenter->setVisible(APPLICATION->settings()->get("ShowGlobalGameTime").toBool());

    int timePlayed = APPLICATION->instances()->getTotalPlayTime();
    if (timePlayed > 0) {
        m_statusCenter->setText(
            tr("Total playtime: %1")
                .arg(Time::prettifyDuration(timePlayed, APPLICATION->settings()->get("ShowGameTimeWithoutDays").toBool())));
    }
}

void MainWindow::updateTerracottaStatus(const TerracottaTypes::StateResponse& state)
{
    if (!Terracotta::instance().isProcessRunning()) {
        m_statusTerracotta->setText(tr("Terracotta: Stopped"));
        m_statusTerracotta->setStyleSheet("color: gray;");
    } else {
        // Show state and room code if available
        QString stateText;
        QString color;
        switch (state.state) {
            case TerracottaTypes::State::Waiting:
            case TerracottaTypes::State::HostScanning:
                stateText = tr("Idle");
                color = "gray";  // Idle state
                break;
            case TerracottaTypes::State::HostStarting:
                stateText = tr("Starting...");
                color = "orange";  // In progress
                break;
            case TerracottaTypes::State::HostOk:
                stateText = tr("Hosting") + (state.room.isEmpty() ? "" : " (" + state.room + ")");
                color = "green";  // Success
                break;
            case TerracottaTypes::State::GuestConnecting:
            case TerracottaTypes::State::GuestStarting:
                stateText = tr("Connecting...");
                color = "orange";  // In progress
                break;
            case TerracottaTypes::State::GuestOk:
                stateText = tr("Connected");
                color = "green";  // Success
                break;
            case TerracottaTypes::State::Exception:
                stateText = tr("Error");
                color = "red";  // Error
                break;
            default:
                stateText = tr("Running");
                color = "green";  // Default running
                break;
        }
        m_statusTerracotta->setText(tr("Terracotta: %1").arg(stateText));
        m_statusTerracotta->setStyleSheet(QString("color: %1;").arg(color));
    }
}

void MainWindow::updateYukariConnectStatus(const YukariConnectTypes::StateResponse& state)
{
    if (!YukariConnect::instance().isProcessRunning()) {
        m_statusYukariConnect->setText(tr("Yukari: Stopped"));
        m_statusYukariConnect->setStyleSheet("color: gray;");
    } else {
        // Show state and room code if available
        QString stateText;
        QString color;
        switch (state.state) {
            case YukariConnectTypes::State::Waiting:
            case YukariConnectTypes::State::HostScanning:
                stateText = tr("Idle");
                color = "gray";  // Idle state
                break;
            case YukariConnectTypes::State::HostStarting:
                stateText = tr("Starting...");
                color = "orange";  // In progress
                break;
            case YukariConnectTypes::State::HostOk:
                stateText = tr("Hosting") + (state.room.isEmpty() ? "" : " (" + state.room + ")");
                color = "green";  // Success
                break;
            case YukariConnectTypes::State::GuestConnecting:
            case YukariConnectTypes::State::GuestStarting:
                stateText = tr("Connecting...");
                color = "orange";  // In progress
                break;
            case YukariConnectTypes::State::GuestOk:
                stateText = tr("Connected");
                color = "green";  // Success
                break;
            case YukariConnectTypes::State::Exception:
                stateText = tr("Error");
                color = "red";  // Error
                break;
            default:
                stateText = tr("Running");
                color = "green";  // Default running
                break;
        }
        m_statusYukariConnect->setText(tr("Yukari: %1").arg(stateText));
        m_statusYukariConnect->setStyleSheet(QString("color: %1;").arg(color));
    }
}

void MainWindow::updateMultiplayerFeatureVisibility()
{
    auto s = APPLICATION->settings();

    // Toolbar visibility - control via widget action removal/addition
    bool showTerracottaToolBar = s->get("ShowTerracottaToolBar").toBool();
    bool showYukariConnectToolBar = s->get("ShowYukariConnectToolBar").toBool();

    // Update toolbar visibility by removing/adding actions
    // This keeps the menu items visible while hiding toolbar buttons
    if (showTerracottaToolBar) {
        if (!ui->mainToolBar->actions().contains(ui->actionTerracottaOnline)) {
            ui->mainToolBar->insertAction(ui->actionHelpButton, ui->actionTerracottaOnline);
        }
    } else {
        ui->mainToolBar->removeAction(ui->actionTerracottaOnline);
    }

    if (showYukariConnectToolBar) {
        if (!ui->mainToolBar->actions().contains(ui->actionYukariConnectOnline)) {
            ui->mainToolBar->insertAction(ui->actionHelpButton, ui->actionYukariConnectOnline);
        }
    } else {
        ui->mainToolBar->removeAction(ui->actionYukariConnectOnline);
    }

    // Status bar visibility
    bool showTerracottaStatusBar = s->get("ShowTerracottaStatusBar").toBool();
    bool showYukariConnectStatusBar = s->get("ShowYukariConnectStatusBar").toBool();

    m_statusTerracotta->setVisible(showTerracottaStatusBar);
    m_statusYukariConnect->setVisible(showYukariConnectStatusBar);

    // Server Preview Toolbar visibility
    bool showServerPreview = s->get("ShowServerPreview").toBool();
    if (m_serverToolBar) {
        m_serverToolBar->setVisible(showServerPreview);
    }
}

// "Instance actions" are actions that require an instance to be selected (i.e. "new instance" is not here)
// Actions that also require other conditions (e.g. a running instance) won't be changed.
void MainWindow::setInstanceActionsEnabled(bool enabled)
{
    updateInstanceLock();
    ui->actionViewSelectedInstFolder->setEnabled(enabled);
    ui->actionExportInstance->setEnabled(enabled);
}

void MainWindow::updateInstanceLock()
{
    const auto id = m_selectedInstance ? m_selectedInstance->id() : QString();
    const bool readOnly = !id.isEmpty() && ClassicInstanceAccess::readOnly(id);
    const bool other = !id.isEmpty() && ClassicInstanceAccess::lockedByOther(id);
    const bool writable = !id.isEmpty() && !readOnly && !other;
    const bool mine = !id.isEmpty() && ClassicInstanceAccess::owned(id);
    m_instanceLock->setChecked(mine);
    // A Store becoming read-only must not strand an existing Classic lock.
    m_instanceLock->setEnabled(writable || mine);
    if (mine)
        m_instanceLock->setText(tr("Unlock instance"));
    else if (readOnly)
        m_instanceLock->setText(tr("Read-only instance directory"));
    else
        m_instanceLock->setText(other ? tr("Locked by another session") : tr("Lock instance"));
    for (auto* action : { ui->actionEditInstance, ui->actionChangeInstGroup, ui->actionDeleteInstance,
                          ui->actionChangeInstIcon, ui->actionCreateInstanceShortcut })
        action->setEnabled(writable);
    ui->actionCopyInstance->setEnabled(!id.isEmpty() && !other && APPLICATION->instanceStores() && APPLICATION->instanceStores()->defaultStore());
    const bool canRename = writable && m_selectedInstance->canEdit();
    if (!canRename && m_nameLabel->isEnabled())
        m_nameLabel->cancelEditing();
    ui->actionRenameInstance->setEnabled(canRename);
    m_nameLabel->setEnabled(canRename);
    changeIconButton->setEnabled(writable);
    ui->actionLaunchInstance->setEnabled(writable && m_selectedInstance->canLaunch());
    if (m_selectedInstance) updateLaunchButton();
}

void MainWindow::refreshCurrentInstance()
{
    auto current = view->selectionModel()->currentIndex();
    instanceChanged(current, current);
}

void MainWindow::setupNewLayout()
{
    // Keep instance toolbar identical on the right
    if (!m_serverToolBar) {
        m_serverToolBar = new WideBar(this);
        m_serverToolBar->setOrientation(Qt::Vertical);
        const auto setting_name = QString("WideBarVisibility_ServerToolBar");
        serverToolbarSetting = APPLICATION->settings()->getOrRegisterSetting(setting_name);
        m_serverToolBar->setVisibilityState(QByteArray::fromBase64(serverToolbarSetting->get().toString().toUtf8()));
        if (!m_serverPreviewWidget) {
            m_serverPreviewWidget = new ServerPreviewWidget(this);
            m_serverToolBar->addWidget(m_serverPreviewWidget);
        }
        addToolBar(Qt::RightToolBarArea, m_serverToolBar);
        bool showServerPreview = APPLICATION->settings()->get("ShowServerPreview").toBool();
        m_serverToolBar->setVisible(showServerPreview);
    }
    ui->instanceToolBar->setVisible(true);
    ui->instanceToolBar->setOrientation(Qt::Vertical);
    addToolBar(Qt::RightToolBarArea, ui->instanceToolBar);

    // Reuse main toolbar vertically on the left
    ui->mainToolBar->setAllowedAreas(Qt::AllToolBarAreas);
    ui->mainToolBar->setOrientation(Qt::Vertical);
    addToolBar(Qt::LeftToolBarArea, ui->mainToolBar);
    if (m_accountsSpacer) {
        m_accountsSpacer->setVisible(true);
        m_accountsSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    if (!m_userHeaderWidget) {
        m_userHeaderWidget = new UserHeaderWidget(this);
        m_userHeaderAction = ui->mainToolBar->insertWidget(
            ui->mainToolBar->actions().isEmpty() ? nullptr : ui->mainToolBar->actions().first(), m_userHeaderWidget);
        auto icon = ui->actionAccountsButton->icon();
        m_userHeaderWidget->setAvatar(icon);
        m_userHeaderWidget->setName(ui->actionAccountsButton->text());
        m_userHeaderWidget->setMenu(ui->accountsMenu);
    }
    // Move original actions to the bottom (after the spacer) for new UI
    ui->mainToolBar->removeAction(ui->actionSettings);
    ui->mainToolBar->removeAction(ui->actionTerracottaOnline);
    ui->mainToolBar->removeAction(ui->actionYukariConnectOnline);
    ui->mainToolBar->addAction(ui->actionSettings);
    ui->mainToolBar->addAction(ui->actionTerracottaOnline);
    ui->mainToolBar->addAction(ui->actionYukariConnectOnline);
    // Hide duplicated accounts button on the toolbar (user header handles it)
    ui->actionAccountsButton->setVisible(false);
}

void MainWindow::setupOldLayout()
{
    // Restore main toolbar to top, horizontal
    ui->mainToolBar->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea);
    ui->mainToolBar->setOrientation(Qt::Horizontal);
    addToolBar(Qt::TopToolBarArea, ui->mainToolBar);
    if (m_accountsSpacer) {
        m_accountsSpacer->setVisible(true);
    }
    if (m_userHeaderAction) {
        ui->mainToolBar->removeAction(m_userHeaderAction);
        m_userHeaderAction = nullptr;
        delete m_userHeaderWidget;
        m_userHeaderWidget = nullptr;
    }
    // Restore original action order around the help button
    ui->mainToolBar->removeAction(ui->actionSettings);
    ui->mainToolBar->removeAction(ui->actionTerracottaOnline);
    ui->mainToolBar->removeAction(ui->actionYukariConnectOnline);
    ui->mainToolBar->insertAction(ui->actionHelpButton, ui->actionSettings);
    ui->mainToolBar->insertAction(ui->actionHelpButton, ui->actionTerracottaOnline);
    ui->mainToolBar->insertAction(ui->actionHelpButton, ui->actionYukariConnectOnline);
    // Restore action visibility
    ui->actionAccountsButton->setVisible(true);
    ui->actionSettings->setVisible(true);
    ui->actionTerracottaOnline->setVisible(true);
    ui->actionYukariConnectOnline->setVisible(true);
    // Restore instance toolbar to right and vertical
    ui->instanceToolBar->setOrientation(Qt::Vertical);
    addToolBar(Qt::RightToolBarArea, ui->instanceToolBar);
}

void MainWindow::setToolBarButtonWidths(QToolBar* toolBar)
{
    if (!toolBar)
        return;

    // Find all QToolButton widgets in the toolbar
    QList<QToolButton*> buttons;
    int maxWidth = 0;

    for (auto* widget : toolBar->findChildren<QToolButton*>()) {
        // Skip the toolbar extension button
        if (widget->objectName() == "qt_toolbar_ext_button")
            continue;
        widget->setMinimumWidth(0);
        widget->setMaximumWidth(16777215);
        int w = widget->sizeHint().width();
        qDebug() << "Button:" << widget->text() << "width:" << w;
        maxWidth = qMax(maxWidth, w);
        buttons.append(widget);
    }

    // Add some padding
    maxWidth += 10;
    qDebug() << "Max button width:" << maxWidth << "Total buttons:" << buttons.count();

    // Apply uniform width using stylesheet
    QString style = QString("QToolButton { max-width: %1px; min-width: %1px; }").arg(maxWidth);
    for (auto* button : buttons) {
        button->setStyleSheet(style);
        qDebug() << "Set button" << button->text() << "to fixed width:" << maxWidth;
    }
}
