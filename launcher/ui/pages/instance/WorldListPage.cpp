// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2022 TheKodeToad <TheKodeToad@proton.me>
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

#include "WorldListPage.h"
#include "ui/ClassicInstanceAccess.h"
#include "tasks/ConcurrentTask.h"
#include "ui/dialogs/ProgressDialog.h"
#include "minecraft/WorldList.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui_WorldListPage.h"

#include <ui/widgets/PageContainer.h>
#include <QClipboard>
#include <QCursor>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFileInfo>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QPersistentModelIndex>
#include <QProcess>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QTreeView>
#include <utility>
#include <Qt>

#include "Commandline.h"
#include "FileSystem.h"
#include "Json.h"
#include "settings/SettingsObject.h"
#include "tools/MCEditTool.h"

#include "DesktopServices.h"
#include "ui/GuiUtil.h"

#include "Application.h"
#include "DataPackPage.h"

namespace {
void runWorldTask(QWidget* parent, WorldList* worlds, std::unique_ptr<Task> task)
{
    if (!task)
        return;
    const auto access = worlds->acquireWrite();
    if (!access) {
        QMessageBox::warning(parent, QObject::tr("Worlds"), QObject::tr("Instance unavailable or locked by another session."));
        return;
    }
    QString failure;
    ProgressDialog dialog(parent);
    QObject::connect(task.get(), &Task::failed, &dialog, [&](const QString& reason) { failure = reason; });
    dialog.execWithTask(task.get());
    if (!failure.isEmpty())
        QMessageBox::warning(parent, QObject::tr("World operation failed"), failure);
}
}  // namespace

class WorldListProxyModel : public QSortFilterProxyModel {
    Q_OBJECT

   public:
    WorldListProxyModel(QObject* parent) : QSortFilterProxyModel(parent) {}

    virtual QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const
    {
        QModelIndex sourceIndex = mapToSource(index);

        if (index.column() == 0 && role == Qt::DecorationRole) {
            WorldList* worlds = qobject_cast<WorldList*>(sourceModel());
            auto iconFile = worlds->data(sourceIndex, WorldList::IconFileRole).toString();
            if (iconFile.isNull()) {
                // NOTE: Minecraft uses the same placeholder for servers AND worlds
                return QIcon::fromTheme("unknown_server");
            }
            return QIcon(iconFile);
        }

        return sourceIndex.data(role);
    }
};

WorldListPage::WorldListPage(MinecraftInstance* inst, WorldList* worlds, QWidget* parent)
    : QMainWindow(parent), m_inst(inst), ui(new Ui::WorldListPage), m_worlds(worlds), m_worldToolsMenu(new QMenu(this))
{
    ui->setupUi(this);

    ui->toolBar->insertSpacer(ui->actionRefresh);

    WorldListProxyModel* proxy = new WorldListProxyModel(this);
    proxy->setSortCaseSensitivity(Qt::CaseInsensitive);
    proxy->setSourceModel(m_worlds);
    proxy->setSortRole(Qt::UserRole);
    ui->worldTreeView->setSortingEnabled(true);
    ui->worldTreeView->setModel(proxy);
    ui->worldTreeView->installEventFilter(this);
    ui->worldTreeView->setContextMenuPolicy(Qt::CustomContextMenu);
    ui->worldTreeView->setIconSize(QSize(64, 64));
    connect(ui->worldTreeView, &QTreeView::customContextMenuRequested, this, &WorldListPage::ShowContextMenu);

    auto head = ui->worldTreeView->header();
    head->setSectionResizeMode(0, QHeaderView::Stretch);
    head->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    head->setSectionResizeMode(4, QHeaderView::ResizeToContents);

    connect(ui->worldTreeView->selectionModel(), &QItemSelectionModel::selectionChanged, this, &WorldListPage::worldChanged);
    connect(proxy, &QAbstractItemModel::rowsRemoved, this, &WorldListPage::worldChanged);
    connect(proxy, &QAbstractItemModel::modelReset, this, &WorldListPage::worldChanged);

    ui->actionWorldTools->setMenu(m_worldToolsMenu);
    connect(ui->actionWorldTools, &QAction::triggered, this, [this] {
        if (getSelectedWorld().isValid() && !m_worldToolsMenu->isEmpty())
            m_worldToolsMenu->popup(QCursor::pos());
    });
    if (const auto tools = APPLICATION->settings()->getSetting("WorldTools")) {
        connect(tools.get(), &Setting::SettingChanged, this, &WorldListPage::populateWorldToolsMenu);
        connect(tools.get(), &Setting::settingReset, this, &WorldListPage::populateWorldToolsMenu);
    }
    connect(m_worlds, &WorldList::operationFailed, this, [this](const QString& reason) {
        QMessageBox::warning(this, tr("World operation failed"), reason);
    }, Qt::QueuedConnection);
    worldChanged();
}

void WorldListPage::openedImpl()
{
    m_worlds->startWatching();
    populateWorldToolsMenu();

    if (!m_inst || !m_inst->traits().contains("feature:is_quick_play_singleplayer")) {
        ui->toolBar->removeAction(ui->actionJoin);
    }

    auto const setting_name = QString("WideBarVisibility_%1").arg(id());
    m_wide_bar_setting = APPLICATION->settings()->getOrRegisterSetting(setting_name);

    ui->toolBar->setVisibilityState(QByteArray::fromBase64(m_wide_bar_setting->get().toString().toUtf8()));
}

void WorldListPage::closedImpl()
{
    m_worlds->stopWatching();

    m_wide_bar_setting->set(QString::fromUtf8(ui->toolBar->getVisibilityState().toBase64()));
}

WorldListPage::~WorldListPage()
{
    m_worlds->stopWatching();
    delete ui;
}

void WorldListPage::ShowContextMenu(const QPoint& pos)
{
    auto menu = ui->toolBar->createContextMenu(this, tr("Context menu"));
    menu->exec(ui->worldTreeView->mapToGlobal(pos));
    delete menu;
}

QMenu* WorldListPage::createPopupMenu()
{
    QMenu* filteredMenu = QMainWindow::createPopupMenu();
    filteredMenu->removeAction(ui->toolBar->toggleViewAction());
    return filteredMenu;
}

bool WorldListPage::shouldDisplay() const
{
    return true;
}

void WorldListPage::retranslate()
{
    ui->retranslateUi(this);
    populateWorldToolsMenu();
}

bool WorldListPage::worldListFilter(QKeyEvent* keyEvent)
{
    if (keyEvent->key() == Qt::Key_Delete) {
        on_actionRemove_triggered();
        return true;
    }
    return QWidget::eventFilter(ui->worldTreeView, keyEvent);
}

bool WorldListPage::eventFilter(QObject* obj, QEvent* ev)
{
    if (ev->type() != QEvent::KeyPress) {
        return QWidget::eventFilter(obj, ev);
    }
    QKeyEvent* keyEvent = static_cast<QKeyEvent*>(ev);
    if (obj == ui->worldTreeView)
        return worldListFilter(keyEvent);
    return QWidget::eventFilter(obj, ev);
}

void WorldListPage::on_actionRemove_triggered()
{
    const auto rows = ui->worldTreeView->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return;
    auto* proxy = static_cast<QSortFilterProxyModel*>(ui->worldTreeView->model());
    QList<QPersistentModelIndex> selected;
    QStringList names;
    for (const auto& row : rows) {
        const auto index = proxy->mapToSource(row);
        selected.append(QPersistentModelIndex(index));
        names.append(index.data(WorldList::NameRole).toString());
    }
    if (!worldSafetyNagQuestion(tr("Delete worlds")))
        return;
    const auto result = CustomMessageBox::selectable(this, tr("Confirm Deletion"),
        tr("These worlds may be gone forever. Delete the following worlds?\n\n%1").arg(names.join('\n')),
        QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)->exec();
    if (result != QMessageBox::Yes)
        return;
    auto batch = std::make_unique<ConcurrentTask>(tr("Deleting worlds"), 3);
    for (const auto& index : std::as_const(selected)) {
        if (!index.isValid())
            return;
        auto task = m_worlds->createDeleteWorldTask(index.row());
        if (!task)
            return;
        batch->addTask(Task::Ptr(task.release()));
    }
    runWorldTask(this, m_worlds, std::move(batch));
}

void WorldListPage::on_actionView_Folder_triggered()
{
    DesktopServices::openPath(m_worlds->dir().absolutePath(), true);
}

void WorldListPage::on_actionData_Packs_triggered()
{
    const QPersistentModelIndex index = getSelectedWorld();

    if (!index.isValid()) {
        return;
    }

    if (!worldSafetyNagQuestion(tr("Manage Data Packs")) || !index.isValid())
        return;

    const auto access = m_worlds->acquireWrite();
    if (!access || !index.isValid())
        return;
    const QString fullPath = m_worlds->data(index, WorldList::FolderRole).toString();
    const QString folder = FS::PathCombine(fullPath, "datapacks");

    auto dialog = new QDialog(this);
    dialog->setWindowTitle(tr("Data packs for %1").arg(m_worlds->data(index, WorldList::NameRole).toString()));
    dialog->setWindowModality(Qt::WindowModal);

    dialog->resize(static_cast<int>(std::max(0.5 * window()->width(), 400.0)),
                   static_cast<int>(std::max(0.75 * window()->height(), 400.0)));
    dialog->restoreGeometry(QByteArray::fromBase64(APPLICATION->settings()->get("DataPackDownloadGeometry").toByteArray()));

    GenericPageProvider provider(dialog->windowTitle());

    bool isIndexed = !APPLICATION->settings()->get("ModMetadataDisabled").toBool();
    m_datapackModel.reset(new DataPackFolderModel(folder, m_inst, isIndexed, true));

    provider.addPageCreator([this] { return new DataPackPage(m_inst, m_datapackModel.get(), this); });

    auto layout = new QVBoxLayout(dialog);

    auto focusStealer = new QPushButton(dialog);
    layout->addWidget(focusStealer);
    focusStealer->setDefault(true);
    focusStealer->hide();

    auto pageContainer = new PageContainer(&provider, {}, dialog);
    pageContainer->hidePageList();
    layout->addWidget(pageContainer);

    auto buttonBox = new QDialogButtonBox(QDialogButtonBox::Close | QDialogButtonBox::Help);
    connect(buttonBox, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(buttonBox, &QDialogButtonBox::helpRequested, pageContainer, &PageContainer::help);
    layout->addWidget(buttonBox);

    dialog->setLayout(layout);

    dialog->exec();

    APPLICATION->settings()->set("DataPackDownloadGeometry", dialog->saveGeometry().toBase64());
}

void WorldListPage::on_actionReset_Icon_triggered()
{
    auto proxiedIndex = getSelectedWorld();

    if (!proxiedIndex.isValid())
        return;

    if (m_worlds->resetIcon(proxiedIndex.row())) {
        ui->actionReset_Icon->setEnabled(false);
    } else {
        QMessageBox::warning(this, tr("Reset icon"), tr("Could not reset the world icon."));
    }
}

QModelIndex WorldListPage::getSelectedWorld()
{
    const auto selected = ui->worldTreeView->selectionModel()->selectedRows();
    if (selected.size() != 1)
        return {};
    auto* proxy = static_cast<QSortFilterProxyModel*>(ui->worldTreeView->model());
    return proxy->mapToSource(selected.first());
}

void WorldListPage::on_actionCopy_Seed_triggered()
{
    const QPersistentModelIndex index = getSelectedWorld();

    if (!index.isValid()) {
        return;
    }
    int64_t seed = m_worlds->data(index, WorldList::SeedRole).toLongLong();
    APPLICATION->clipboard()->setText(QString::number(seed));
}

void WorldListPage::on_actionMCEdit_triggered()
{
    if (m_mceditStarting)
        return;

    auto mcedit = APPLICATION->mcedit();

    const QString mceditPath = mcedit->path();

    const QPersistentModelIndex index = getSelectedWorld();

    if (!index.isValid()) {
        return;
    }

    if (!worldSafetyNagQuestion(tr("Open World in MCEdit")) || !index.isValid() || ClassicInstanceAccess::locked(m_inst))
        return;

    auto fullPath = m_worlds->data(index, WorldList::FolderRole).toString();

    auto program = mcedit->getProgramPath();
    if (program.size()) {
#ifdef Q_OS_WIN32
        if (!QProcess::startDetached(program, { fullPath }, mceditPath)) {
            mceditError();
        }
#else
        m_mceditProcess.reset(new LoggedProcess());
        m_mceditProcess->setDetachable(true);
        connect(m_mceditProcess.get(), &LoggedProcess::stateChanged, this, &WorldListPage::mceditState);
        m_mceditProcess->start(program, { fullPath });
        m_mceditProcess->setWorkingDirectory(mceditPath);
        m_mceditStarting = true;
#endif
    } else {
        QMessageBox::warning(this->parentWidget(), tr("No MCEdit found or set up!"),
                             tr("You do not have MCEdit set up or it was moved.\nYou can set it up in the global settings."));
    }
}

void WorldListPage::mceditError()
{
    QMessageBox::warning(this->parentWidget(), tr("MCEdit failed to start!"),
                         tr("MCEdit failed to start.\nIt may be necessary to reinstall it."));
}

void WorldListPage::mceditState(LoggedProcess::State state)
{
    bool failed = false;
    switch (state) {
        case LoggedProcess::NotRunning:
        case LoggedProcess::Starting:
            return;
        case LoggedProcess::FailedToStart:
        case LoggedProcess::Crashed:
        case LoggedProcess::Aborted: {
            failed = true;
        }
        /* fallthrough */
        case LoggedProcess::Running:
        case LoggedProcess::Finished: {
            m_mceditStarting = false;
            break;
        }
    }
    if (failed) {
        mceditError();
    }
}

void WorldListPage::populateWorldToolsMenu()
{
    m_worldToolsMenu->clear();
    const auto tools = Json::toMap(APPLICATION->settings()->get("WorldTools").toString());
    for (auto it = tools.cbegin(); it != tools.cend(); ++it) {
        const auto name = it.key().trimmed();
        if (name.isEmpty() || it.value().typeId() != QMetaType::QString)
            continue;
        auto* action = m_worldToolsMenu->addAction(QString(name).replace('&', "&&"));
        connect(action, &QAction::triggered, this, [this, name, command = it.value().toString()] { launchWorldTool(name, command); });
    }
    if (m_worldToolsMenu->isEmpty()) {
        m_worldToolsMenu->addAction(tr("No Tools Added"))->setEnabled(false);
        m_worldToolsMenu->addSeparator();
        auto* settings = m_worldToolsMenu->addAction(tr("Open Settings"));
        // Applying settings rebuilds this menu and deletes the triggering action.
        connect(settings, &QAction::triggered, this, [this] { APPLICATION->ShowGlobalSettings(this, "external-tools"); }, Qt::QueuedConnection);
    }
    ui->actionWorldTools->setEnabled(getSelectedWorld().isValid());
}

void WorldListPage::launchWorldTool(const QString& name, QString command)
{
    const QPersistentModelIndex world = getSelectedWorld();
    if (!world.isValid())
        return;
    const auto folder = world.data(WorldList::FolderRole).toString();
    // The world watcher can reset or reorder the model while the safety dialog is open.
    if (!worldSafetyNagQuestion(name) || ClassicInstanceAccess::locked(m_inst))
        return;
    if (!world.isValid() || world != getSelectedWorld() || world.data(WorldList::FolderRole).toString() != folder)
        return;
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        QMessageBox::warning(this, tr("Tool failed to start!"), tr("The selected world folder no longer exists."));
        return;
    }

    QProcessEnvironment variables;
    variables.insert("WORLD_PATH", folder);
    auto args = Commandline::process(command, variables);
    if (args.isEmpty()) {
        QMessageBox::warning(this, tr("Invalid command"), tr("The tool command is empty."));
        return;
    }

    // The editor must outlive the instance dialog, just like Luna's standalone MCEdit.
    QProcess process;
    process.setProgram(args.takeFirst());
    process.setArguments(args);
    process.setWorkingDirectory(folder);
    if (!process.startDetached()) {
        QMessageBox::warning(this, tr("Tool failed to start!"), tr("The tool could not be started.\nError: %1").arg(process.errorString()));
    }
}

void WorldListPage::worldChanged()
{
    const QPersistentModelIndex index = getSelectedWorld();
    bool enable = index.isValid();
    ui->actionCopy_Seed->setEnabled(enable);
    ui->actionMCEdit->setEnabled(enable);
    ui->actionWorldTools->setEnabled(enable);
    ui->actionRemove->setEnabled(ui->worldTreeView->selectionModel()->hasSelection());
    ui->actionCopy->setEnabled(enable);
    ui->actionRename->setEnabled(enable);
    ui->actionData_Packs->setEnabled(enable);
    bool hasIcon = !index.data(WorldList::IconFileRole).isNull();
    ui->actionReset_Icon->setEnabled(enable && hasIcon);

    auto supportsJoin = m_inst && m_inst->traits().contains("feature:is_quick_play_singleplayer");
    ui->actionJoin->setEnabled(enable && supportsJoin);

    if (!supportsJoin) {
        ui->toolBar->removeAction(ui->actionJoin);
    }
}

void WorldListPage::on_actionAdd_triggered()
{
    auto list = GuiUtil::browseForFiles(displayName(), tr("Select a Minecraft world zip"), tr("Minecraft World Zip File") + " (*.zip)",
                                        QString(), this->parentWidget());
    if (list.empty() || !worldSafetyNagQuestion(tr("Import worlds")))
        return;
    auto batch = std::make_unique<ConcurrentTask>(tr("Importing worlds"), 3);
    for (const auto& filename : std::as_const(list))
        batch->addTask(Task::Ptr(m_worlds->createInstallWorldTask(QFileInfo(filename)).release()));
    runWorldTask(this, m_worlds, std::move(batch));
}

bool WorldListPage::isWorldSafe(QModelIndex)
{
    return !m_inst->isRunning();
}

bool WorldListPage::worldSafetyNagQuestion(const QString& actionType)
{
    if (!isWorldSafe(getSelectedWorld())) {
        auto result = QMessageBox::question(
            this, actionType, tr("Changing a world while Minecraft is running is potentially unsafe.\nDo you wish to proceed?"));
        if (result == QMessageBox::No) {
            return false;
        }
    }
    return true;
}

void WorldListPage::on_actionCopy_triggered()
{
    const QPersistentModelIndex index = getSelectedWorld();
    if (!index.isValid() || !worldSafetyNagQuestion(tr("Copy World")) || !index.isValid())
        return;
    bool ok = false;
    const auto name = QInputDialog::getText(this, tr("World name"), tr("Enter a new name for the copy."), QLineEdit::Normal,
                                            index.data(WorldList::NameRole).toString(), &ok);
    if (ok && !name.trimmed().isEmpty() && index.isValid())
        runWorldTask(this, m_worlds, m_worlds->createCopyWorldTask(index.row(), name));
}

void WorldListPage::on_actionRename_triggered()
{
    const QPersistentModelIndex index = getSelectedWorld();
    if (!index.isValid() || !worldSafetyNagQuestion(tr("Rename World")) || !index.isValid())
        return;
    bool ok = false;
    const auto name = QInputDialog::getText(this, tr("World name"), tr("Enter a new world name."), QLineEdit::Normal,
                                            index.data(WorldList::NameRole).toString(), &ok);
    if (!ok || name.trimmed().isEmpty() || !index.isValid())
        return;
    runWorldTask(this, m_worlds, m_worlds->createRenameWorldTask(index.row(), name));
}

void WorldListPage::on_actionRefresh_triggered()
{
    m_worlds->refreshAsync();
}

void WorldListPage::on_actionJoin_triggered()
{
    const QPersistentModelIndex index = getSelectedWorld();
    if (!index.isValid()) {
        return;
    }
    if (ClassicInstanceAccess::locked(m_inst))
        return;
    const auto folder = m_worlds->allWorlds().at(index.row()).folderName();
    APPLICATION->launch(m_inst, LaunchMode::Normal, std::make_shared<MinecraftTarget>(MinecraftTarget::parse(folder, true)));
}

#include "WorldListPage.moc"
