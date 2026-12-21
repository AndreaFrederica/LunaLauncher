// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2022 TheKodeToad <TheKodeToad@proton.me>
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include "ModFolderPage.h"
#include "minecraft/mod/Resource.h"
#include "ui/dialogs/ExportToModListDialog.h"
#include "ui/dialogs/InstallLoaderDialog.h"
#include "ui_ExternalResourcesPage.h"

#include <QAbstractItemModel>
#include <QAction>
#include <QEvent>
#include <QKeyEvent>
#include <QInputDialog>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QSortFilterProxyModel>
#include <algorithm>
#include <memory>

#include "Application.h"

#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/ResourceDownloadDialog.h"
#include "ui/dialogs/ResourceUpdateDialog.h"

#include "minecraft/PackProfile.h"
#include "minecraft/VersionFilterData.h"
#include "minecraft/mod/Mod.h"
#include "minecraft/mod/ModAutoCategorize.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/tasks/ModPreflightTask.h"

#include "server/ServerInstance.h"

#include "tasks/ConcurrentTask.h"
#include "tasks/Task.h"
#include "ui/dialogs/ModPreflightDialog.h"
#include "ui/dialogs/ProgressDialog.h"

ModFolderPage::ModFolderPage(BaseInstance* inst, ModFolderModel* model, QWidget* parent)
    : ExternalResourcesPage(inst, model, parent), m_model(model)
{
    ui->actionDownloadItem->setText(tr("Download Mods"));
    ui->actionDownloadItem->setToolTip(tr("Download mods from online mod platforms"));
    ui->actionDownloadItem->setEnabled(true);
    ui->actionsToolbar->insertActionBefore(ui->actionAddItem, ui->actionDownloadItem);

    connect(ui->actionDownloadItem, &QAction::triggered, this, &ModFolderPage::downloadMods);

    ui->actionUpdateItem->setToolTip(tr("Try to check or update all selected mods (all mods if none are selected)"));
    connect(ui->actionUpdateItem, &QAction::triggered, this, [this] { updateMods(); });
    ui->actionsToolbar->insertActionBefore(ui->actionAddItem, ui->actionUpdateItem);

    auto updateMenu = new QMenu(this);

    auto update = updateMenu->addAction(tr("Check for Updates"));
    connect(update, &QAction::triggered, this, [this] { updateMods(); });
    const auto addChannelAction = [this, updateMenu](const QString& label, QStringList types) {
        connect(updateMenu->addAction(label), &QAction::triggered, this, [this, types = std::move(types)] { updateMods(false, types); });
    };
    addChannelAction(tr("Check for Updates (Release only)"), { "release" });
    addChannelAction(tr("Check for Updates (Release and Beta)"), { "release", "beta" });
    addChannelAction(tr("Check for Updates (Release, Beta and Alpha)"), { "release", "beta", "alpha" });

    updateMenu->addAction(ui->actionVerifyItemDependencies);
    connect(ui->actionVerifyItemDependencies, &QAction::triggered, this, [this] { updateMods(true); });

    auto depsDisabled = APPLICATION->settings()->getSetting("ModDependenciesDisabled");
    ui->actionVerifyItemDependencies->setVisible(!depsDisabled->get().toBool());
    connect(depsDisabled.get(), &Setting::SettingChanged, this,
            [this](const Setting&, const QVariant& value) { ui->actionVerifyItemDependencies->setVisible(!value.toBool()); });

    updateMenu->addAction(ui->actionResetItemMetadata);
    connect(ui->actionResetItemMetadata, &QAction::triggered, this, &ModFolderPage::deleteModMetadata);

    ui->actionUpdateItem->setMenu(updateMenu);

    ui->actionChangeVersion->setToolTip(tr("Change a mod's version."));
    connect(ui->actionChangeVersion, &QAction::triggered, this, &ModFolderPage::changeModVersion);
    ui->actionsToolbar->insertActionAfter(ui->actionUpdateItem, ui->actionChangeVersion);
    ui->actionsToolbar->insertActionAfter(ui->actionChangeVersion, ui->actionLockUpdates);
    ui->actionsToolbar->insertActionAfter(ui->actionLockUpdates, ui->actionUnlockUpdates);

    auto* setCategoryAction = new QAction(tr("Set Category…"), this);
    setCategoryAction->setToolTip(tr("Assign a category/section to the selected mods."));
    connect(setCategoryAction, &QAction::triggered, this, &ModFolderPage::setModCategory);
    ui->actionsToolbar->insertActionAfter(ui->actionUnlockUpdates, setCategoryAction);

    auto* autoCategoryAction = new QAction(tr("Auto Categorize"), this);
    autoCategoryAction->setToolTip(tr("Automatically categorize mods from Modrinth/CurseForge metadata (keeps manual categories by default)."));
    connect(autoCategoryAction, &QAction::triggered, this, &ModFolderPage::autoCategorizeMods);
    ui->actionsToolbar->insertActionAfter(setCategoryAction, autoCategoryAction);

    // Mod preflight: statically check installed mods for conflicts / missing /
    // mismatched dependencies before launching, and show the dependency tree.
    ui->actionValidateMods->setText(tr("Validate Mods"));
    ui->actionValidateMods->setToolTip(tr("Check installed mods for conflicts, missing dependencies and version mismatches"));
    connect(ui->actionValidateMods, &QAction::triggered, this, &ModFolderPage::validateMods);
    ui->actionsToolbar->insertActionAfter(ui->actionUpdateItem, ui->actionValidateMods);

    ui->actionViewHomepage->setToolTip(tr("View the homepages of all selected mods."));

    ui->actionExportMetadata->setToolTip(tr("Export mod's metadata to text."));
    connect(ui->actionExportMetadata, &QAction::triggered, this, &ModFolderPage::exportModMetadata);
    ui->actionsToolbar->insertActionAfter(ui->actionViewHomepage, ui->actionExportMetadata);

    ui->actionsToolbar->insertActionAfter(ui->actionViewFolder, ui->actionViewConfigs);
}

bool ModFolderPage::shouldDisplay() const
{
    return true;
}

void ModFolderPage::updateFrame(const QModelIndex& current, [[maybe_unused]] const QModelIndex& previous)
{
    auto sourceCurrent = m_filterModel->mapToSource(current);
    int row = sourceCurrent.row();
    const Mod& mod = m_model->at(row);
    ui->frame->updateWithMod(mod);
}

void ModFolderPage::setModCategory()
{
    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection());
    auto mods_list = m_model->selectedResources(selection.indexes());
    if (mods_list.isEmpty()) {
        CustomMessageBox::selectable(this, tr("Set Category"), tr("Please select one or more mods first."), QMessageBox::Information)->exec();
        return;
    }

    QStringList choices;
    choices << QString();
    choices << m_model->categories();
    const QString current = m_model->categoryForResource(*mods_list.first());
    int currentIdx = qMax(0, choices.indexOf(current));

    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        this,
        tr("Set Mod Category"),
        tr("Choose or type a category for %n selected mod(s) (leave empty to clear):", "", mods_list.size()),
        choices,
        currentIdx,
        true,
        &ok);
    if (!ok)
        return;

    QStringList fileNames;
    for (const auto* mod : mods_list)
        fileNames.append(mod->fileinfo().fileName());
    m_model->setCategoryFor(fileNames, chosen.trimmed());
}

void ModFolderPage::autoCategorizeMods()
{
    if (m_model->empty()) {
        CustomMessageBox::selectable(this, tr("Auto Categorize"), tr("No mods installed in this instance."), QMessageBox::Information)->exec();
        return;
    }

    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection());
    auto selected = m_model->selectedResources(selection.indexes());

    QList<ModAutoCategorize::Item> items;
    int alreadyCategorized = 0;
    if (!selected.isEmpty()) {
        for (const auto* res : selected) {
            if (const auto* mod = dynamic_cast<const Mod*>(res)) {
                if (!m_model->categoryForResource(*mod).isEmpty())
                    alreadyCategorized++;
                items.append(ModAutoCategorize::Item::fromMod(*mod));
            }
        }
    } else {
        for (int i = 0; i < m_model->size(); ++i) {
            const auto& mod = m_model->at(i);
            if (!m_model->categoryForResource(mod).isEmpty())
                alreadyCategorized++;
            items.append(ModAutoCategorize::Item::fromMod(mod));
        }
    }

    bool overwrite = false;
    if (alreadyCategorized > 0 && alreadyCategorized == items.size()) {
        auto answer = CustomMessageBox::selectable(
                          this, tr("Auto Categorize"),
                          tr("All %n target mod(s) already have categories. Overwrite existing categories with online metadata?", "", items.size()),
                          QMessageBox::Question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                          ->exec();
        if (answer != QMessageBox::Yes)
            return;
        overwrite = true;
    }

    const bool preferChinese = QLocale().name().startsWith(QStringLiteral("zh"), Qt::CaseInsensitive);
    auto result = std::make_shared<ModAutoCategorize::Result>();
    auto task = makeShared<ModAutoCategorize::AutoCategorizeTask>(m_model->dir(), items, overwrite, preferChinese, result);

    ProgressDialog dlg(this);
    dlg.setWindowTitle(tr("Auto Categorize Mods"));
    if (dlg.execWithTask(task.get()) != QDialog::Accepted)
        return;

    m_model->reloadCategories();
    CustomMessageBox::selectable(
        this, tr("Auto Categorize"),
        tr("Categorized %1 mod(s). Skipped %2 already categorized, %3 unresolved.")
            .arg(result->categorized)
            .arg(result->skippedExisting)
            .arg(result->unresolved),
        QMessageBox::Information)
        ->exec();
}

void ModFolderPage::removeItems(const QItemSelection& selection)
{
    if (m_instance != nullptr && m_instance->isRunning()) {
        auto response = CustomMessageBox::selectable(this, tr("Confirm Delete"),
                                                     tr("If you remove mods while the game is running it may crash your game.\n"
                                                        "Are you sure you want to do this?"),
                                                     QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                            ->exec();

        if (response != QMessageBox::Yes)
            return;
    }

    auto indexes = selection.indexes();
    auto affected = m_model->getAffectedMods(indexes, EnableAction::DISABLE);
    if (!affected.isEmpty()) {
        auto response = CustomMessageBox::selectable(this, tr("Confirm Disable"),
                                                     tr("The mods you are trying to delete are required by %1 mods.\n"
                                                        "Do you want to disable them?")
                                                         .arg(affected.length()),
                                                     QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
                                                     QMessageBox::Cancel)
                            ->exec();

        if (response == QMessageBox::Cancel) {
            return;
        }
        if (response == QMessageBox::Yes) {
            m_model->setResourceEnabled(affected, EnableAction::DISABLE);
        }
    }
    if (canModifyResources()) m_model->deleteResources(indexes);
}

void ModFolderPage::downloadMods()
{
    // Luna feature: server instances can download server-side mods after their loader is configured.
    if (m_instance->traits().contains("server")) {
        auto serverInst = dynamic_cast<ServerInstance*>(m_instance);
        if (!serverInst) {
            return;
        }

        if (serverInst->getModLoaderTypes() == 0) {
            auto response = QMessageBox::warning(this, tr("Mod Loader Not Configured"),
                                                 tr("You need to configure the mod loader type before downloading mods.\n"
                                                    "Would you like to open the Mod Loader configuration page?"),
                                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

            if (response == QMessageBox::Yes) {
                QMessageBox::information(this, tr("Info"),
                                         tr("Please go to the 'Mod Loader' page in the settings to configure your server's mod loader."));
            }
            return;
        }

        m_downloadDialog = new ResourceDownload::ModDownloadDialog(this, m_model, m_instance);
        connect(this, &QObject::destroyed, m_downloadDialog, &QDialog::close);
        connect(m_downloadDialog, &QDialog::finished, this, &ModFolderPage::downloadDialogFinished);

        m_downloadDialog->open();
        return;
    }

    // Vanilla/PCL/HMCL instances use the Minecraft implementation through
    // VanillaInstance.  `typeName()` intentionally remains "Vanilla" for
    // provenance/UI purposes, so using it as a capability check made the
    // Download Mods action silently return before opening its dialog.
    auto minecraftInstance = dynamic_cast<MinecraftInstance*>(m_instance);
    if (!minecraftInstance)
        return;

    auto profile = minecraftInstance->getPackProfile();
    if (!profile)
        return;
    if (!profile->getModLoaders().has_value()) {
        if (handleNoModLoader()) {
            return;
        }
    }

    m_downloadDialog = new ResourceDownload::ModDownloadDialog(this, m_model, m_instance);
    connect(this, &QObject::destroyed, m_downloadDialog, &QDialog::close);
    connect(m_downloadDialog, &QDialog::finished, this, &ModFolderPage::downloadDialogFinished);

    m_downloadDialog->open();
}

void ModFolderPage::downloadDialogFinished(int result)
{
    if (result && m_downloadDialog && canModifyResources())
        m_downloadDialog->startDownloads();
    if (m_downloadDialog)
        m_downloadDialog->deleteLater();
}

void ModFolderPage::updateMods(bool includeDeps, std::optional<QStringList> releaseTypeOverride)
{
    QList<ModPlatform::ModLoaderType> loaders;
    if (const auto* client = dynamic_cast<MinecraftInstance*>(m_instance)) {
        const auto profile = client->getPackProfile();
        if (!profile || (!profile->getModLoaders().has_value() && handleNoModLoader()))
            return;
        loaders = profile->getModLoadersList();
    } else if (const auto* server = dynamic_cast<ServerInstance*>(m_instance)) {
        loaders = ModPlatform::modLoaderTypesToList(server->getModLoaderTypes());
        if (loaders.isEmpty()) {
            QMessageBox::warning(this, tr("Missing Mod Loader"), tr("Configure the server's mod loader before checking for updates."));
            return;
        }
    } else {
        return;
    }
    if (APPLICATION->settings()->get("ModMetadataDisabled").toBool()) {
        QMessageBox::critical(this, tr("Error"), tr("Mod updates are unavailable when metadata is disabled!"));
        return;
    }
    if (m_instance != nullptr && m_instance->isRunning()) {
        auto response =
            CustomMessageBox::selectable(this, tr("Confirm Update"),
                                         tr("Updating mods while the game is running may cause mod duplication and game crashes.\n"
                                            "The old files may not be deleted as they are in use.\n"
                                            "Are you sure you want to do this?"),
                                         QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                ->exec();

        if (response != QMessageBox::Yes)
            return;
    }
    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection()).indexes();

    auto mods_list = m_model->selectedResources(selection);
    bool use_all = mods_list.empty();
    if (use_all)
        mods_list = m_model->allResources();
    if (mods_list.isEmpty()) {
        CustomMessageBox::selectable(this, tr("Update checker"), tr("There are no mods to update."), QMessageBox::Information)->exec();
        return;
    }

    ResourceUpdateDialog update_dialog(this, m_instance, m_model, mods_list, includeDeps, std::move(loaders));
    update_dialog.checkCandidates(std::move(releaseTypeOverride));

    if (update_dialog.aborted()) {
        CustomMessageBox::selectable(this, tr("Aborted"), tr("The mod updater was aborted!"), QMessageBox::Warning)->show();
        return;
    }
    if (update_dialog.noUpdates()) {
        QString message{ tr("'%1' is up-to-date! :)").arg(mods_list.front()->name()) };
        if (mods_list.size() > 1) {
            if (use_all) {
                message = tr("All mods are up-to-date! :)");
            } else {
                message = tr("All selected mods are up-to-date! :)");
            }
        }
        CustomMessageBox::selectable(this, tr("Update checker"), message)->exec();
        return;
    }

    if (update_dialog.exec() && canModifyResources()) {
        update_dialog.startDownloads();
    }
}

void ModFolderPage::validateMods()
{
    auto mods = m_model->allMods();
    if (mods.isEmpty()) {
        CustomMessageBox::selectable(this, tr("Validate Mods"), tr("There are no mods to validate."), QMessageBox::Information)->exec();
        return;
    }

    auto mcInst = dynamic_cast<MinecraftInstance*>(m_instance);
    if (!mcInst) {
        CustomMessageBox::selectable(this, tr("Validate Mods"), tr("This instance type does not support mod validation."),
                                     QMessageBox::Warning)->exec();
        return;
    }

    auto task = makeShared<ModPreflightTask>(mcInst, mods);
    ProgressDialog loadDialog(this);
    loadDialog.showSkipButton();
    loadDialog.execWithTask(task.get());

    if (!task->wasSuccessful()) {
        CustomMessageBox::selectable(this, tr("Validate Mods"), task->failReason().isEmpty() ? tr("Validation failed.") : task->failReason(),
                                     QMessageBox::Critical)->exec();
        return;
    }

    ModPreflightDialog dialog(this, task->result());
    dialog.exec();
}

void ModFolderPage::deleteModMetadata()
{
    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection()).indexes();
    auto selectionCount = m_model->selectedMods(selection).length();
    if (selectionCount == 0)
        return;
    if (selectionCount > 1) {
        auto response = CustomMessageBox::selectable(this, tr("Confirm Removal"),
                                                     tr("You are about to remove the metadata for %1 mods.\n"
                                                        "Are you sure?")
                                                         .arg(selectionCount),
                                                     QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                            ->exec();

        if (response != QMessageBox::Yes)
            return;
    }

    if (canModifyResources()) m_model->deleteMetadata(selection);
}

void ModFolderPage::changeModVersion()
{
    auto minecraftInstance = dynamic_cast<MinecraftInstance*>(m_instance);
    if (!minecraftInstance)
        return;

    auto profile = minecraftInstance->getPackProfile();
    if (!profile)
        return;
    if (!profile->getModLoaders().has_value()) {
        if (handleNoModLoader()) {
            return;
        }
    }
    if (APPLICATION->settings()->get("ModMetadataDisabled").toBool()) {
        QMessageBox::critical(this, tr("Error"), tr("Mod updates are unavailable when metadata is disabled!"));
        return;
    }
    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection()).indexes();
    auto mods_list = m_model->selectedMods(selection);
    if (mods_list.length() != 1 || mods_list[0]->metadata() == nullptr)
        return;

    m_downloadDialog = new ResourceDownload::ModDownloadDialog(this, m_model, m_instance);
    connect(this, &QObject::destroyed, m_downloadDialog, &QDialog::close);
    connect(m_downloadDialog, &QDialog::finished, this, &ModFolderPage::downloadDialogFinished);

    m_downloadDialog->setResourceMetadata((*mods_list.begin())->metadata());
    m_downloadDialog->open();
}

void ModFolderPage::exportModMetadata()
{
    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection()).indexes();
    auto selectedMods = m_model->selectedMods(selection);
    if (selectedMods.length() == 0)
        selectedMods = m_model->allMods();

    std::sort(selectedMods.begin(), selectedMods.end(), [](const Mod* a, const Mod* b) { return a->name() < b->name(); });
    ExportToModListDialog dlg(m_instance->name(), selectedMods, this);
    dlg.exec();
}

CoreModFolderPage::CoreModFolderPage(BaseInstance* inst, ModFolderModel* mods, QWidget* parent) : ModFolderPage(inst, mods, parent)
{
    auto mcInst = dynamic_cast<MinecraftInstance*>(m_instance);
    if (mcInst) {
        auto version = mcInst->getPackProfile();
        if (version && version->getComponent("net.minecraftforge") && version->getComponent("net.minecraft")) {
            auto minecraftCmp = version->getComponent("net.minecraft");
            if (!minecraftCmp->m_loaded) {
                version->reload(Net::Mode::Offline);
                auto update = version->getCurrentTask();
                if (update) {
                    connect(update.get(), &Task::finished, this, [this] {
                        if (m_container) {
                            m_container->refreshContainer();
                        }
                    });
                    if (!update->isRunning()) {
                        update->start();
                    }
                }
            }
        }
    }
}

bool CoreModFolderPage::shouldDisplay() const
{
    if (ModFolderPage::shouldDisplay()) {
        auto inst = dynamic_cast<MinecraftInstance*>(m_instance);
        if (!inst)
            return true;

        auto version = inst->getPackProfile();
        if (!version || !version->getComponent("net.minecraftforge") || !version->getComponent("net.minecraft"))
            return false;
        auto minecraftCmp = version->getComponent("net.minecraft");
        return minecraftCmp->m_loaded && minecraftCmp->getReleaseDateTime() < g_VersionFilterData.legacyCutoffDate;
    }
    return false;
}

NilModFolderPage::NilModFolderPage(BaseInstance* inst, ModFolderModel* mods, QWidget* parent) : ModFolderPage(inst, mods, parent) {}

bool NilModFolderPage::shouldDisplay() const
{
    return m_model->dir().exists();
}

// Helper function so this doesn't need to be duplicated 3 times
inline bool ModFolderPage::handleNoModLoader()
{
    int resp =
        QMessageBox::question(this, this->tr("Missing Mod Loader"),
                              this->tr("You need to install a compatible mod loader before installing mods. Would you like to do so?"),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    switch (resp) {
        case QMessageBox::Yes: {
            // Should be safe
            auto profile = static_cast<MinecraftInstance*>(this->m_instance)->getPackProfile();
            InstallLoaderDialog dialog(profile.get(), QString(), this);
            bool ret = dialog.exec();
            this->m_container->refreshContainer();

            // returning negation of dialog.exec which'll be true if the install loader dialog got canceled/closed
            // and false if the user went through and installed a loader
            return !ret;
        }
        case QMessageBox::No: {
            // Nothing happens the dialog is already closing
            // returning true so the caller doesn't go and continue with opening it's dialog without a mod loader
            return true;
        }
        default: {
            // Unreachable
            // returning true as a safety measure
            return true;
        }
    }
}
