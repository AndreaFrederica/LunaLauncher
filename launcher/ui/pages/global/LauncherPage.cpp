// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
 *  Copyright (c) 2022 dada513 <dada513@protonmail.com>
 *  Copyright (C) 2022 Tayou <git@tayou.org>
 *  Copyright (C) 2024 TheKodeToad <TheKodeToad@proton.me>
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

#include "LauncherPage.h"
#include "ui_LauncherPage.h"

#include <QDir>
#include <QDialog>
#include <QFileDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QTextCharFormat>

#include <FileSystem.h>
#include "Application.h"
#include "DataMigrationTask.h"
#include "Json.h"
#include "modplatform/ModIndex.h"
#include "settings/SettingsObject.h"
#include "ui/themes/ITheme.h"
#include "ui/themes/ThemeManager.h"
#include "updater/ExternalUpdater.h"

#include <QApplication>
#include <QButtonGroup>
#include <QGroupBox>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QStyle>
#include <QVBoxLayout>

#include "ui/dialogs/ProgressDialog.h"

// FIXME: possibly move elsewhere
enum InstSortMode {
    // Sort alphabetically by name.
    Sort_Name,
    // Sort by which instance was launched most recently.
    Sort_LastLaunch
};

LauncherPage::LauncherPage(QWidget* parent) : QWidget(parent), ui(new Ui::LauncherPage)
{
    ui->setupUi(this);
    ui->importPrismSettingsBtn->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));

    ui->sortingModeGroup->setId(ui->sortByNameBtn, Sort_Name);
    ui->sortingModeGroup->setId(ui->sortLastLaunchedBtn, Sort_LastLaunch);

    m_dataLocationBox = new QGroupBox(tr("Data Location"), ui->scrollAreaWidgetContents);
    auto* dataLocationLayout = new QVBoxLayout(m_dataLocationBox);
    m_dataLocationPath = new QLabel(m_dataLocationBox);
    m_dataLocationPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_dataLocationPath->setWordWrap(true);
    m_dataLocationHint = new QLabel(m_dataLocationBox);
    m_dataLocationHint->setWordWrap(true);
    m_portableRadio = new QRadioButton(tr("Portable (UserData next to the launcher)"), m_dataLocationBox);
    m_userDataRadio = new QRadioButton(tr("User data directory"), m_dataLocationBox);
    auto* dataLocationGroup = new QButtonGroup(m_dataLocationBox);
    dataLocationGroup->addButton(m_portableRadio);
    dataLocationGroup->addButton(m_userDataRadio);
    m_switchDataLocationButton = new QPushButton(tr("Copy data and switch"), m_dataLocationBox);
    dataLocationLayout->addWidget(m_dataLocationPath);
    dataLocationLayout->addWidget(m_portableRadio);
    dataLocationLayout->addWidget(m_userDataRadio);
    dataLocationLayout->addWidget(m_dataLocationHint);
    dataLocationLayout->addWidget(m_switchDataLocationButton);
    if (auto* layout = qobject_cast<QVBoxLayout*>(ui->scrollAreaWidgetContents->layout()))
        layout->insertWidget(0, m_dataLocationBox);
    connect(m_switchDataLocationButton, &QPushButton::clicked, this, [this] {
        switchDataLocation(m_portableRadio->isChecked());
    });
    refreshDataLocation();

    loadSettings();

    ui->updateSettingsBox->setHidden(!APPLICATION->updater());
}

LauncherPage::~LauncherPage()
{
    delete ui;
}

bool LauncherPage::apply()
{
    applySettings();
    return true;
}

void LauncherPage::on_iconsDirBrowseBtn_clicked()
{
    QString raw_dir = QFileDialog::getExistingDirectory(this, tr("Icons Folder"), ui->iconsDirTextBox->text());

    // do not allow current dir - it's dirty. Do not allow dirs that don't exist
    if (!raw_dir.isEmpty() && QDir(raw_dir).exists()) {
        QString cooked_dir = FS::NormalizePath(raw_dir);
        ui->iconsDirTextBox->setText(cooked_dir);
    }
}

void LauncherPage::on_modsDirBrowseBtn_clicked()
{
    QString raw_dir = QFileDialog::getExistingDirectory(this, tr("Mods Folder"), ui->modsDirTextBox->text());

    // do not allow current dir - it's dirty. Do not allow dirs that don't exist
    if (!raw_dir.isEmpty() && QDir(raw_dir).exists()) {
        QString cooked_dir = FS::NormalizePath(raw_dir);
        ui->modsDirTextBox->setText(cooked_dir);
    }
}

void LauncherPage::on_downloadsDirBrowseBtn_clicked()
{
    QString raw_dir = QFileDialog::getExistingDirectory(this, tr("Downloads Folder"), ui->downloadsDirTextBox->text());

    if (!raw_dir.isEmpty() && QDir(raw_dir).exists()) {
        QString cooked_dir = FS::NormalizePath(raw_dir);
        ui->downloadsDirTextBox->setText(cooked_dir);
    }
}

void LauncherPage::on_javaDirBrowseBtn_clicked()
{
    QString raw_dir = QFileDialog::getExistingDirectory(this, tr("Java Folder"), ui->javaDirTextBox->text());

    if (!raw_dir.isEmpty() && QDir(raw_dir).exists()) {
        QString cooked_dir = FS::NormalizePath(raw_dir);
        ui->javaDirTextBox->setText(cooked_dir);
    }
}

void LauncherPage::on_templateDirBrowseBtn_clicked()
{
    QString rawDir = QFileDialog::getExistingDirectory(this, tr("Instance Template Folder"), ui->templateDirTextBox->text());

    if (!rawDir.isEmpty() && QDir(rawDir).exists()) {
        QString cookedDir = FS::NormalizePath(rawDir);
        ui->templateDirTextBox->setText(cookedDir);
    }
}

void LauncherPage::on_skinsDirBrowseBtn_clicked()
{
    QString raw_dir = QFileDialog::getExistingDirectory(this, tr("Skins Folder"), ui->skinsDirTextBox->text());

    // do not allow current dir - it's dirty. Do not allow dirs that don't exist
    if (!raw_dir.isEmpty() && QDir(raw_dir).exists()) {
        QString cooked_dir = FS::NormalizePath(raw_dir);
        ui->skinsDirTextBox->setText(cooked_dir);
    }
}

void LauncherPage::on_importPrismSettingsBtn_clicked()
{
    const auto answer = QMessageBox::question(
        this, tr("Re-import Prism Launcher Settings"),
        tr("This will overwrite Luna Launcher settings that also exist in Prism Launcher. Luna-only settings will be kept. Continue?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) {
        return;
    }

    QString errorMessage;
    const int imported = APPLICATION->importPrismSettings(&errorMessage);
    if (imported < 0) {
        QMessageBox::critical(this, tr("Import Failed"), errorMessage);
        return;
    }
    if (imported == 0) {
        QMessageBox::warning(this, tr("Nothing Imported"), tr("No compatible Prism Launcher settings were found."));
        return;
    }

    loadSettings();
    QMessageBox::information(this, tr("Import Complete"), tr("Imported %1 settings from Prism Launcher.").arg(imported));

    // Other settings pages cache their values, so close without applying stale controls.
    if (auto dialog = qobject_cast<QDialog*>(window())) {
        dialog->reject();
    }
}

void LauncherPage::on_metadataEnableBtn_clicked()
{
    ui->metadataWarningLabel->setHidden(ui->metadataEnableBtn->isChecked());
}

void LauncherPage::refreshDataLocation()
{
    if (!m_dataLocationBox) return;
    const auto status = APPLICATION->dataLocationStatus();
    const bool portable = status.value("portable").toBool();
    m_portableRadio->setChecked(portable);
    m_userDataRadio->setChecked(!portable);
    const auto target = portable ? status.value("systemPath").toString() : status.value("portablePath").toString();
    m_dataLocationPath->setText(tr("Current: %1").arg(QDir::toNativeSeparators(status.value("current").toString())));
    m_dataLocationHint->setText(tr("Switching changes the launcher data profile to:\n%1\nInstances remain in their configured stores. A restart is required.")
                                    .arg(QDir::toNativeSeparators(target)));
    m_switchDataLocationButton->setEnabled(true);
}

void LauncherPage::switchDataLocation(bool portable)
{
    const auto status = APPLICATION->dataLocationStatus();
    if (status.value("portable").toBool() == portable) {
        QMessageBox::information(this, tr("Data Location"), tr("The launcher is already using this data location."));
        return;
    }
    if (QCoreApplication::arguments().contains("--dir")) {
        QMessageBox::warning(this, tr("Data Location"),
                             tr("The launcher was started with --dir, which overrides this setting. Restart without --dir to use the selected data location."));
    }
    QMessageBox choice(this);
    choice.setWindowTitle(tr("Switch Data Location"));
    choice.setText(tr("Choose how to switch the launcher data profile."));
    choice.setInformativeText(tr("Instance stores stay in place and can be enabled independently after the restart."));
    auto* switchOnly = choice.addButton(tr("Switch only"), QMessageBox::AcceptRole);
    auto* copyData = choice.addButton(tr("Copy launcher data"), QMessageBox::ActionRole);
    choice.addButton(QMessageBox::Cancel);
    choice.exec();
    if (choice.clickedButton() != switchOnly && choice.clickedButton() != copyData) return;
    const bool shouldCopyData = choice.clickedButton() == copyData;

    QString error;
    if (shouldCopyData) {
        auto task = APPLICATION->createDataLocationTask(portable, &error);
        if (!task) {
            QMessageBox::critical(this, tr("Data Location"), error);
            return;
        }
        ProgressDialog dialog(this);
        dialog.showSkipButton(tr("Cancel"));
        if (!dialog.execWithTask(task.get())) {
            if (task->getState() != Task::State::AbortedByUser)
                QMessageBox::critical(this, tr("Data Location"), task->failReason());
            return;
        }
    }
    if (!APPLICATION->finishDataLocationSwitch(portable, &error)) {
        QMessageBox::critical(this, tr("Data Location"), error);
        return;
    }
    m_portableRadio->setChecked(portable);
    m_userDataRadio->setChecked(!portable);
    const auto statusAfter = APPLICATION->dataLocationStatus();
    m_dataLocationPath->setText(tr("Current: %1").arg(QDir::toNativeSeparators(statusAfter.value("current").toString())));
    m_dataLocationHint->setText(tr("Data will be loaded from %1 after restart.")
                                    .arg(QDir::toNativeSeparators(portable ? statusAfter.value("portablePath").toString()
                                                                           : statusAfter.value("systemPath").toString())));
    const auto restart = QMessageBox::question(this, tr("Restart Required"),
                                                tr("The data location has been switched. Restart the launcher now?"),
                                                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (restart == QMessageBox::Yes) {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
        qApp->quit();
    }
}

void LauncherPage::applySettings()
{
    auto s = APPLICATION->settings();

    // Updates
    if (APPLICATION->updater()) {
        APPLICATION->updater()->setAutomaticallyChecksForUpdates(ui->autoUpdateCheckBox->isChecked());
        APPLICATION->updater()->setUpdateCheckInterval(ui->updateIntervalSpinBox->value() * 3600);
    }

    s->set("MenuBarInsteadOfToolBar", ui->preferMenuBarCheckBox->isChecked());

    s->set("DownloadDiagnostics", ui->downloadDiagnostics->isChecked());
    s->set("ShowDownloadEngine", ui->showDownloadEngine->isChecked());
    s->set("OverwriteForgeUid", ui->overwriteForgeUid->isChecked());
    s->set("KeepImportedClientFilename", ui->keepClientFilename->isChecked());
    s->set("FileOperationThreadLimit", ui->fileThreads->value());
    s->set("NumberOfConcurrentTasks", ui->numberOfConcurrentTasksSpinBox->value());
    s->set("NumberOfConcurrentDownloads", ui->numberOfConcurrentDownloadsSpinBox->value());
    s->set("NetworkRetryLimit", ui->networkRetryLimitSpinBox->value());
    s->set("NumberOfManualRetries", ui->numberOfManualRetriesSpinBox->value());
    s->set("RequestTimeout", ui->timeoutSecondsSpinBox->value());

    // Console settings
    s->set("ConsoleMaxLines", ui->lineLimitSpinBox->value());
    s->set("ConsoleOverflowStop", ui->checkStopLogging->checkState() != Qt::Unchecked);

    // Folders
    // TODO: Offer to move instances to new instance folder.
    s->set("CentralModsDir", ui->modsDirTextBox->text());
    s->set("IconsDir", ui->iconsDirTextBox->text());
    s->set("DownloadsDir", ui->downloadsDirTextBox->text());
    s->set("SkinsDir", ui->skinsDirTextBox->text());
    s->set("JavaDir", ui->javaDirTextBox->text());
    s->set("TemplateDir", ui->templateDirTextBox->text());
    s->set("DownloadsDirWatchRecursive", ui->downloadsDirWatchRecursiveCheckBox->isChecked());
    s->set("MoveModsFromDownloadsDir", ui->downloadsDirMoveCheckBox->isChecked());

    // Instance
    auto sortMode = (InstSortMode)ui->sortingModeGroup->checkedId();
    switch (sortMode) {
        case Sort_LastLaunch:
            s->set("InstSortMode", "LastLaunch");
            break;
        case Sort_Name:
        default:
            s->set("InstSortMode", "Name");
            break;
    }
    // New UI layout toggle (applied on next restart)
    s->set("UseNewUI", ui->useNewUICheckBox->isChecked());
    s->set("InstanceToolbarFixedWidth", ui->fixedInstanceToolbarWidthCheckBox->isChecked());
    s->set("McModSearchEnabled", ui->mcmodSearchEnabledCheckBox->isChecked());
    s->set("ShowNewsBar", ui->showNewsBarCheckBox->isChecked());
    s->set("StatusBarVisible", ui->showStatusBarCheckBox->isChecked());

    if (ui->askToRenameDirBtn->isChecked()) {
        s->set("InstRenamingMode", "AskEverytime");
    } else if (ui->alwaysRenameDirBtn->isChecked()) {
        s->set("InstRenamingMode", "PhysicalDir");
    } else if (ui->neverRenameDirBtn->isChecked()) {
        s->set("InstRenamingMode", "MetadataOnly");
    }
    s->set("EditInstanceOnDoubleClick", ui->editInstanceOnDoubleClick->isChecked());
    s->set("DownloadGameFilesDuringInstanceCreation", ui->downloadGameFilesBtn->isChecked());

    // Mods
    s->set("ModMetadataDisabled", !ui->metadataEnableBtn->isChecked());
    switch (ui->releaseChannelCombo->currentIndex()) {
        case 1: s->set("ModUpdateReleaseTypes", QStringLiteral("[\"release\"]")); break;
        case 2: s->set("ModUpdateReleaseTypes", QStringLiteral("[\"release\",\"beta\"]")); break;
        case 0: s->set("ModUpdateReleaseTypes", QStringLiteral("[]")); break;
        default: break;
    }
    s->set("ModDependenciesDisabled", !ui->dependenciesEnableBtn->isChecked());
    s->set("ShowModIncompat", ui->showModIncompatCheckBox->isChecked());
    s->set("SkipModpackUpdatePrompt", !ui->modpackUpdatePromptBtn->isChecked());

    // Multiplayer features visibility
    s->set("ShowServerPreview", ui->showServerPreviewCheckBox->isChecked());
    s->set("ServerPreviewDynamicWidth", ui->serverPreviewDynamicWidthCheckBox->isChecked());
    s->set("ShowTerracottaToolBar", ui->showTerracottaToolBarCheckBox->isChecked());
    s->set("ShowYukariConnectToolBar", ui->showYukariConnectToolBarCheckBox->isChecked());
    s->set("ShowTerracottaStatusBar", ui->showTerracottaStatusBarCheckBox->isChecked());
    s->set("ShowYukariConnectStatusBar", ui->showYukariConnectStatusBarCheckBox->isChecked());
}
void LauncherPage::loadSettings()
{
    auto s = APPLICATION->settings();
    // Updates
    if (APPLICATION->updater()) {
        ui->autoUpdateCheckBox->setChecked(APPLICATION->updater()->getAutomaticallyChecksForUpdates());
        ui->updateIntervalSpinBox->setValue(APPLICATION->updater()->getUpdateCheckInterval() / 3600);
    }

    ui->preferMenuBarCheckBox->setChecked(s->get("MenuBarInsteadOfToolBar").toBool());
    ui->useNewUICheckBox->setChecked(s->get("UseNewUI").toBool());
    ui->fixedInstanceToolbarWidthCheckBox->setChecked(s->get("InstanceToolbarFixedWidth").toBool());
    ui->mcmodSearchEnabledCheckBox->setChecked(s->get("McModSearchEnabled").toBool());
    ui->showNewsBarCheckBox->setChecked(s->get("ShowNewsBar").toBool());
    ui->showStatusBarCheckBox->setChecked(s->get("StatusBarVisible").toBool());

    // Multiplayer features visibility
    ui->showServerPreviewCheckBox->setChecked(s->get("ShowServerPreview").toBool());
    ui->serverPreviewDynamicWidthCheckBox->setChecked(s->get("ServerPreviewDynamicWidth").toBool());
    ui->showTerracottaToolBarCheckBox->setChecked(s->get("ShowTerracottaToolBar").toBool());
    ui->showYukariConnectToolBarCheckBox->setChecked(s->get("ShowYukariConnectToolBar").toBool());
    ui->showTerracottaStatusBarCheckBox->setChecked(s->get("ShowTerracottaStatusBar").toBool());
    ui->showYukariConnectStatusBarCheckBox->setChecked(s->get("ShowYukariConnectStatusBar").toBool());

    ui->downloadDiagnostics->setChecked(s->get("DownloadDiagnostics").toBool());
    ui->showDownloadEngine->setChecked(s->get("ShowDownloadEngine").toBool());
    ui->overwriteForgeUid->setChecked(s->get("OverwriteForgeUid").toBool());
    ui->keepClientFilename->setChecked(s->get("KeepImportedClientFilename").toBool());
    ui->fileThreads->setValue(s->get("FileOperationThreadLimit").toInt());
    ui->numberOfConcurrentTasksSpinBox->setValue(s->get("NumberOfConcurrentTasks").toInt());
    ui->numberOfConcurrentDownloadsSpinBox->setValue(s->get("NumberOfConcurrentDownloads").toInt());
    ui->networkRetryLimitSpinBox->setValue(s->get("NetworkRetryLimit").toInt());
    ui->numberOfManualRetriesSpinBox->setValue(s->get("NumberOfManualRetries").toInt());
    ui->timeoutSecondsSpinBox->setValue(s->get("RequestTimeout").toInt());

    // Console settings
    ui->lineLimitSpinBox->setValue(s->get("ConsoleMaxLines").toInt());
    ui->checkStopLogging->setChecked(s->get("ConsoleOverflowStop").toBool());

    // Folders
    ui->modsDirTextBox->setText(s->get("CentralModsDir").toString());
    ui->iconsDirTextBox->setText(s->get("IconsDir").toString());
    ui->downloadsDirTextBox->setText(s->get("DownloadsDir").toString());
    ui->skinsDirTextBox->setText(s->get("SkinsDir").toString());
    ui->javaDirTextBox->setText(s->get("JavaDir").toString());
    ui->templateDirTextBox->setText(s->get("TemplateDir").toString());
    ui->downloadsDirWatchRecursiveCheckBox->setChecked(s->get("DownloadsDirWatchRecursive").toBool());
    ui->downloadsDirMoveCheckBox->setChecked(s->get("MoveModsFromDownloadsDir").toBool());

    // Instance
    QString sortMode = s->get("InstSortMode").toString();
    if (sortMode == "LastLaunch") {
        ui->sortLastLaunchedBtn->setChecked(true);
    } else {
        ui->sortByNameBtn->setChecked(true);
    }

    QString renamingMode = s->get("InstRenamingMode").toString();
    ui->askToRenameDirBtn->setChecked(renamingMode == "AskEverytime");
    ui->alwaysRenameDirBtn->setChecked(renamingMode == "PhysicalDir");
    ui->neverRenameDirBtn->setChecked(renamingMode == "MetadataOnly");
    ui->editInstanceOnDoubleClick->setChecked(s->get("EditInstanceOnDoubleClick").toBool());
    ui->downloadGameFilesBtn->setChecked(s->get("DownloadGameFilesDuringInstanceCreation").toBool());

    // Mods
    ui->metadataEnableBtn->setChecked(!s->get("ModMetadataDisabled").toBool());
    const auto releaseSetting = s->get("ModUpdateReleaseTypes").toString();
    const auto releaseTypes = ModPlatform::IndexedVersionType::normalizeReleaseTypes(Json::toStringList(releaseSetting));
    auto* channels = ui->releaseChannelCombo;
    if (channels->count() > 3)
        channels->removeItem(3);
    if (releaseSetting == "[]") {
        channels->setCurrentIndex(0);
    } else if (releaseTypes == QStringList{ "release" }) {
        channels->setCurrentIndex(1);
    } else if (releaseTypes.size() == 2 && releaseTypes.contains("release") && releaseTypes.contains("beta")) {
        channels->setCurrentIndex(2);
    } else {
        // A hand-edited preference need not be representable by a Classic preset.
        channels->addItem(tr("Custom selection"));
        channels->setCurrentIndex(3);
    }
    ui->metadataWarningLabel->setHidden(ui->metadataEnableBtn->isChecked());
    ui->dependenciesEnableBtn->setChecked(!s->get("ModDependenciesDisabled").toBool());
    ui->showModIncompatCheckBox->setChecked(s->get("ShowModIncompat").toBool());
    ui->modpackUpdatePromptBtn->setChecked(!s->get("SkipModpackUpdatePrompt").toBool());
}

void LauncherPage::retranslate()
{
    ui->retranslateUi(this);
    if (!m_dataLocationBox) return;
    m_dataLocationBox->setTitle(tr("Data Location"));
    m_portableRadio->setText(tr("Portable (UserData next to the launcher)"));
    m_userDataRadio->setText(tr("User data directory"));
    m_switchDataLocationButton->setText(tr("Copy data and switch"));
    refreshDataLocation();
}
