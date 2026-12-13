// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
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

#include "ExternalToolsPage.h"
#include "ui_ExternalToolsPage.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QMessageBox>
#include <QPersistentModelIndex>
#include <QPushButton>
#include <QStandardPaths>
#include <QTabBar>
#include <QTreeWidget>

#include <FileSystem.h>
#include <tools/MCEditTool.h>
#include "Application.h"
#include "Json.h"
#include "modplatform/flame/CurseForgeDownloadPageService.h"
#include "settings/SettingsObject.h"
#include "tools/BaseProfiler.h"

ExternalToolsPage::ExternalToolsPage(QWidget* parent) : QWidget(parent), ui(new Ui::ExternalToolsPage)
{
    ui->setupUi(this);

    ui->jsonEditorTextBox->setClearButtonEnabled(true);

    ui->mceditLink->setOpenExternalLinks(true);
    ui->jvisualvmLink->setOpenExternalLinks(true);
    ui->jprofilerLink->setOpenExternalLinks(true);

    auto* header = ui->worldToolTree->header();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(0, QHeaderView::Interactive);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setSectionResizeMode(2, QHeaderView::Interactive);
    header->resizeSection(0, 150);
    header->resizeSection(2, 36);
    loadSettings();
}

ExternalToolsPage::~ExternalToolsPage()
{
    delete ui;
}

void ExternalToolsPage::loadSettings()
{
    auto s = APPLICATION->settings();
    ui->jprofilerPathEdit->setText(s->get("JProfilerPath").toString());
    ui->jvisualvmPathEdit->setText(s->get("JVisualVMPath").toString());
    ui->mceditPathEdit->setText(s->get("MCEditPath").toString());
    ui->curseForgeExternalToolPathEdit->setText(s->get("CurseForgeExternalToolPath").toString());
    ui->curseForgeExternalToolEnabledCheckBox->setChecked(s->get("CurseForgeExternalToolEnabled").toBool());
    on_curseForgeExternalToolEnabledCheckBox_toggled(ui->curseForgeExternalToolEnabledCheckBox->isChecked());

    // Editors
    ui->jsonEditorTextBox->setText(s->get("JsonEditor").toString());

    ui->worldToolTree->clear();
    const auto tools = Json::toMap(s->get("WorldTools").toString());
    for (auto it = tools.cbegin(); it != tools.cend(); ++it) {
        if (it.value().typeId() == QMetaType::QString)
            addWorldTool(it.key(), it.value().toString());
    }
}

QTreeWidgetItem* ExternalToolsPage::addWorldTool(const QString& name, const QString& command)
{
    auto* tree = ui->worldToolTree;
    auto* item = new QTreeWidgetItem(tree, QStringList{ name, command });
    item->setFlags(item->flags() | Qt::ItemIsEditable);
    auto* browse = new QPushButton("...", tree);
    browse->setFixedWidth(30);
    browse->setToolTip(tr("Select Executable"));
    tree->setItemWidget(item, 2, browse);
    connect(browse, &QPushButton::clicked, this, [this, tree, row = QPersistentModelIndex(tree->indexFromItem(item))] {
#ifdef Q_OS_WIN
        const QString filter = tr("Executables (*.exe *.bat);;All Files (*)");
#else
        const QString filter = tr("All Files (*)");
#endif
        QString path = QFileDialog::getOpenFileName(this, tr("Select Executable"), {}, filter);
        if (path.isEmpty() || !row.isValid())
            return;
        const QFileInfo info(path);
        if (!info.isFile() || !info.isExecutable()) {
            QMessageBox::warning(this, tr("Invalid command"), tr("The selected file is not executable"));
            return;
        }
        // Commandline::process uses backslash escapes in quotes, unlike QProcess::splitCommand.
        path.replace('\\', "\\\\").replace('"', "\\\"");
        auto* target = tree->itemFromIndex(row);
        target->setText(1, QStringLiteral("\"%1\" ${WORLD_PATH}").arg(path));
        if (target->text(0).trimmed().isEmpty())
            target->setText(0, info.baseName());
    });
    return item;
}

void ExternalToolsPage::on_worldToolAddBtn_clicked()
{
    auto* item = addWorldTool({}, {});
    ui->worldToolTree->setCurrentItem(item);
    ui->worldToolTree->editItem(item, 0);
}

void ExternalToolsPage::on_worldToolRemoveBtn_clicked()
{
    const auto selected = ui->worldToolTree->selectedItems();
    for (auto* item : selected)
        delete item;
}

void ExternalToolsPage::applySettings()
{
    auto s = APPLICATION->settings();

    s->set("JProfilerPath", ui->jprofilerPathEdit->text());
    s->set("JVisualVMPath", ui->jvisualvmPathEdit->text());
    s->set("MCEditPath", ui->mceditPathEdit->text());
    s->set("CurseForgeExternalToolEnabled", ui->curseForgeExternalToolEnabledCheckBox->isChecked());
    const auto configuredCurseForgeTool = ui->curseForgeExternalToolPathEdit->text().trimmed();
    const auto resolvedCurseForgeTool = CurseForgeDownloadPageService::resolveExternalToolPath(configuredCurseForgeTool);
    s->set("CurseForgeExternalToolPath", resolvedCurseForgeTool.isEmpty() ? configuredCurseForgeTool : resolvedCurseForgeTool);

    // Editors
    QString jsonEditor = ui->jsonEditorTextBox->text();
    if (!jsonEditor.isEmpty() && (!QFileInfo(jsonEditor).exists() || !QFileInfo(jsonEditor).isExecutable())) {
        QString found = QStandardPaths::findExecutable(jsonEditor);
        if (!found.isEmpty()) {
            jsonEditor = found;
        }
    }
    s->set("JsonEditor", jsonEditor);

    QVariantMap tools;
    for (int i = 0; i < ui->worldToolTree->topLevelItemCount(); ++i) {
        const auto* item = ui->worldToolTree->topLevelItem(i);
        const auto name = item->text(0).trimmed();
        const auto command = item->text(1).trimmed();
        if (!name.isEmpty() && !command.isEmpty())
            tools.insert(name, command);
    }
    s->set("WorldTools", Json::fromMap(tools));
}

void ExternalToolsPage::on_jprofilerPathBtn_clicked()
{
    QString raw_dir = ui->jprofilerPathEdit->text();
    QString error;
    do {
        raw_dir = QFileDialog::getExistingDirectory(this, tr("JProfiler Folder"), raw_dir);
        if (raw_dir.isEmpty()) {
            break;
        }
        QString cooked_dir = FS::NormalizePath(raw_dir);
        if (!APPLICATION->profilers()["jprofiler"]->check(cooked_dir, &error)) {
            QMessageBox::critical(this, tr("Error"), tr("Error while checking JProfiler install:\n%1").arg(error));
            continue;
        } else {
            ui->jprofilerPathEdit->setText(cooked_dir);
            break;
        }
    } while (1);
}
void ExternalToolsPage::on_jprofilerCheckBtn_clicked()
{
    QString error;
    if (!APPLICATION->profilers()["jprofiler"]->check(ui->jprofilerPathEdit->text(), &error)) {
        QMessageBox::critical(this, tr("Error"), tr("Error while checking JProfiler install:\n%1").arg(error));
    } else {
        QMessageBox::information(this, tr("OK"), tr("JProfiler setup seems to be OK"));
    }
}

void ExternalToolsPage::on_jvisualvmPathBtn_clicked()
{
    QString raw_dir = ui->jvisualvmPathEdit->text();
    QString error;
    do {
        raw_dir = QFileDialog::getOpenFileName(this, tr("VisualVM Executable"), raw_dir);
        if (raw_dir.isEmpty()) {
            break;
        }
        QString cooked_dir = FS::NormalizePath(raw_dir);
        if (!APPLICATION->profilers()["jvisualvm"]->check(cooked_dir, &error)) {
            QMessageBox::critical(this, tr("Error"), tr("Error while checking VisualVM install:\n%1").arg(error));
            continue;
        } else {
            ui->jvisualvmPathEdit->setText(cooked_dir);
            break;
        }
    } while (1);
}
void ExternalToolsPage::on_jvisualvmCheckBtn_clicked()
{
    QString error;
    if (!APPLICATION->profilers()["jvisualvm"]->check(ui->jvisualvmPathEdit->text(), &error)) {
        QMessageBox::critical(this, tr("Error"), tr("Error while checking VisualVM install:\n%1").arg(error));
    } else {
        QMessageBox::information(this, tr("OK"), tr("VisualVM setup seems to be OK"));
    }
}

void ExternalToolsPage::on_mceditPathBtn_clicked()
{
    QString raw_dir = ui->mceditPathEdit->text();
    QString error;
    do {
#ifdef Q_OS_MACOS
        raw_dir = QFileDialog::getOpenFileName(this, tr("MCEdit Application"), raw_dir);
#else
        raw_dir = QFileDialog::getExistingDirectory(this, tr("MCEdit Folder"), raw_dir);
#endif
        if (raw_dir.isEmpty()) {
            break;
        }
        QString cooked_dir = FS::NormalizePath(raw_dir);
        if (!APPLICATION->mcedit()->check(cooked_dir, error)) {
            QMessageBox::critical(this, tr("Error"), tr("Error while checking MCEdit install:\n%1").arg(error));
            continue;
        } else {
            ui->mceditPathEdit->setText(cooked_dir);
            break;
        }
    } while (1);
}
void ExternalToolsPage::on_mceditCheckBtn_clicked()
{
    QString error;
    if (!APPLICATION->mcedit()->check(ui->mceditPathEdit->text(), error)) {
        QMessageBox::critical(this, tr("Error"), tr("Error while checking MCEdit install:\n%1").arg(error));
    } else {
        QMessageBox::information(this, tr("OK"), tr("MCEdit setup seems to be OK"));
    }
}

void ExternalToolsPage::on_jsonEditorBrowseBtn_clicked()
{
    QString raw_file = QFileDialog::getOpenFileName(this, tr("Text Editor"),
                                                    ui->jsonEditorTextBox->text().isEmpty()
#if defined(Q_OS_LINUX)
                                                        ? QString("/usr/bin")
#else
                                                        ? QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation).first()
#endif
                                                        : ui->jsonEditorTextBox->text());

    if (raw_file.isEmpty()) {
        return;
    }
    QString cooked_file = FS::NormalizePath(raw_file);

    // it has to exist and be an executable
    if (QFileInfo(cooked_file).exists() && QFileInfo(cooked_file).isExecutable()) {
        ui->jsonEditorTextBox->setText(cooked_file);
    } else {
        QMessageBox::warning(this, tr("Invalid"), tr("The file chosen does not seem to be an executable"));
    }
}

void ExternalToolsPage::on_curseForgeExternalToolBrowseBtn_clicked()
{
    const auto rawFile =
        QFileDialog::getOpenFileName(this, tr("CurseForge External Download Tool"), ui->curseForgeExternalToolPathEdit->text());
    if (rawFile.isEmpty())
        return;

    const auto executable = CurseForgeDownloadPageService::resolveExternalToolPath(FS::NormalizePath(rawFile));
    if (executable.isEmpty()) {
        QMessageBox::warning(this, tr("Invalid"), tr("The selected file does not seem to be executable."));
        return;
    }
    ui->curseForgeExternalToolPathEdit->setText(executable);
}

void ExternalToolsPage::on_curseForgeExternalToolCheckBtn_clicked()
{
    QString error;
    bool supportsHeadless = false;
    if (!CurseForgeDownloadPageService::probeExternalTool(ui->curseForgeExternalToolPathEdit->text(), &error, &supportsHeadless)) {
        QMessageBox::critical(this, tr("Error"), tr("The CurseForge external download tool is not compatible:\n%1").arg(error));
        return;
    }

    QMessageBox::information(this, tr("OK"),
                             supportsHeadless ? tr("The tool supports the required protocol and headless operation.")
                                              : tr("The tool supports the required protocol but did not declare headless operation."));
}

void ExternalToolsPage::on_curseForgeExternalToolEnabledCheckBox_toggled(bool enabled)
{
    ui->curseForgeExternalToolPathLabel->setEnabled(enabled);
    ui->curseForgeExternalToolPathEdit->setEnabled(enabled);
    ui->curseForgeExternalToolBrowseBtn->setEnabled(enabled);
    ui->curseForgeExternalToolCheckBtn->setEnabled(enabled);
}

bool ExternalToolsPage::apply()
{
    if (ui->curseForgeExternalToolEnabledCheckBox->isChecked() &&
        CurseForgeDownloadPageService::resolveExternalToolPath(ui->curseForgeExternalToolPathEdit->text()).isEmpty()) {
        QMessageBox::warning(this, tr("Invalid CurseForge tool"),
                             tr("Select an executable CurseForge external download tool or disable tool invocation."));
        return false;
    }
    applySettings();
    return true;
}

void ExternalToolsPage::retranslate()
{
    ui->retranslateUi(this);
}
