// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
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
 */

#include "YggdrasilLoginDialog.h"
#include "ui_YggdrasilLoginDialog.h"

#include <QDesktopServices>
#include <QUrl>

#include "minecraft/auth/AuthFlow.h"

YggdrasilLoginDialog::YggdrasilLoginDialog(QWidget* parent) : QDialog(parent), ui(new Ui::YggdrasilLoginDialog)
{
    ui->setupUi(this);
    ui->authServerEdit->setPlaceholderText(tr("littleskin.cn or a full API URL"));
    ui->sessionServerEdit->setPlaceholderText(tr("Optional, defaults to the authentication address"));

    connect(this, &QDialog::rejected, this, [this] {
        if (m_authflow_task && m_authflow_task->isRunning())
            m_authflow_task->abort();
    });
    loadPresets();

    // Connect button signals
    connect(ui->loginButton, &QPushButton::clicked, this, &YggdrasilLoginDialog::startLogin);
    connect(ui->littleSkinButton, &QPushButton::clicked, this, &YggdrasilLoginDialog::startLittleSkinLogin);
    connect(ui->cancelButton, &QPushButton::clicked, this, &YggdrasilLoginDialog::reject);

    // Connect preset combo box
    connect(ui->presetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index > 0 && index <= m_presets.size()) {
            // index 0 is "Custom", actual presets start at index 1
            const auto& preset = m_presets[index - 1];
            ui->authServerEdit->setText(preset.authUrl);
            ui->sessionServerEdit->setText(preset.authUrl == preset.sessionUrl ? QString() : preset.sessionUrl);
            // Set endpoint configuration from preset
            ui->refreshEndpointEdit->setText(preset.refreshEndpoint);
            ui->validateEndpointEdit->setText(preset.validateEndpoint);
            ui->authenticateEndpointEdit->setText(preset.authenticateEndpoint);
            ui->profileEndpointEdit->setText(preset.profileEndpoint);
            ui->oauthTokenEndpointEdit->setText(preset.oauthTokenEndpoint);
            // Store the current preset's endpoint configuration
            m_currentPreset = preset;
        } else {
            ui->authServerEdit->clear();
            ui->sessionServerEdit->clear();
            ui->refreshEndpointEdit->clear();
            ui->validateEndpointEdit->clear();
            ui->authenticateEndpointEdit->clear();
            ui->profileEndpointEdit->clear();
            ui->oauthTokenEndpointEdit->clear();
            m_currentPreset = YggdrasilPreset();
        }
    });

    // Connect presets button
    connect(ui->presetsButton, &QPushButton::clicked, this, [this]() {
        // TODO: Open YggdrasilPresetsDialog
        // For now, just reload presets
        loadPresets();
    });

    // Enable login button only when required fields are filled
    auto validateInput = [this]() {
        bool valid =
            !ui->usernameEdit->text().isEmpty() && !ui->passwordEdit->text().isEmpty() && !ui->authServerEdit->text().trimmed().isEmpty();
        ui->loginButton->setEnabled(valid && (!m_authflow_task || !m_authflow_task->isRunning()));
    };

    connect(ui->usernameEdit, &QLineEdit::textChanged, validateInput);
    connect(ui->passwordEdit, &QLineEdit::textChanged, validateInput);
    connect(ui->authServerEdit, &QLineEdit::textChanged, validateInput);
    connect(ui->sessionServerEdit, &QLineEdit::textChanged, validateInput);

    // Initially disable login button
    ui->loginButton->setEnabled(false);
}

YggdrasilLoginDialog::~YggdrasilLoginDialog()
{
    delete ui;
}

void YggdrasilLoginDialog::loadPresets()
{
    m_presets = YggdrasilPresets::getAllPresets();

    ui->presetCombo->clear();
    ui->presetCombo->addItem(tr("Custom"), -1);

    for (int i = 0; i < m_presets.size(); i++) {
        ui->presetCombo->addItem(m_presets[i].name, i);
    }

    ui->presetCombo->setCurrentIndex(0);
}

void YggdrasilLoginDialog::startLogin()
{
    if (m_original && m_original->accountData()->yggdrasilConfig.littleSkinConnect) return;
    QString username = ui->usernameEdit->text().trimmed();
    QString password = ui->passwordEdit->text();
    QString authUrl = ui->authServerEdit->text();
    QString sessionUrl = ui->sessionServerEdit->text();

    // Get endpoint configuration from UI (empty string means use default)
    QString refreshEndpoint = ui->refreshEndpointEdit->text().trimmed();
    QString validateEndpoint = ui->validateEndpointEdit->text().trimmed();
    QString authenticateEndpoint = ui->authenticateEndpointEdit->text().trimmed();
    QString profileEndpoint = ui->profileEndpointEdit->text().trimmed();
    QString oauthTokenEndpoint = ui->oauthTokenEndpointEdit->text().trimmed();

    // Get token type from preset or use default (Standard)
    YggdrasilTokenType tokenType = YggdrasilTokenType::Standard;
    int presetIndex = ui->presetCombo->currentIndex();
    if (presetIndex > 0 && presetIndex <= m_presets.size()) {
        tokenType = m_currentPreset.tokenType;
    }

    // Get source name from preset or use "Custom"
    QString sourceName;
    if (presetIndex > 0 && presetIndex <= m_presets.size()) {
        sourceName = m_presets[presetIndex - 1].name;
    } else {
        sourceName = tr("Custom");
    }

    // Create account
    m_account = MinecraftAccount::createYggdrasil(username, password, authUrl, sessionUrl, sourceName, refreshEndpoint, validateEndpoint,
                                                  authenticateEndpoint, profileEndpoint, oauthTokenEndpoint, tokenType);

    if (m_original) m_account->accountData()->yggdrasilConfig = m_original->accountData()->yggdrasilConfig;

    // Start auth flow
    m_authflow_task = m_account->login(false);

    connect(m_authflow_task.get(), &Task::failed, this, &YggdrasilLoginDialog::onTaskFailed);
    connect(m_authflow_task.get(), &Task::succeeded, this, &YggdrasilLoginDialog::onAuthFlowSucceeded);
    connect(m_authflow_task.get(), &Task::aborted, this, &YggdrasilLoginDialog::onAuthFlowAborted);
    connect(m_authflow_task.get(), &Task::status, this, &YggdrasilLoginDialog::onAuthFlowStatus);

    ui->littleSkinButton->setEnabled(false);
    m_authflow_task->start();

    ui->loginButton->setEnabled(false);
    ui->loginButton->setText(tr("Logging in..."));
    ui->cancelButton->setText(tr("Cancel"));
}

void YggdrasilLoginDialog::startLittleSkinLogin()
{
    m_account = MinecraftAccount::createLittleSkinConnect();
    if (m_original) m_account->accountData()->yggdrasilConfig.oauthClientId = m_original->accountData()->yggdrasilConfig.oauthClientId;
    m_authflow_task = m_account->login(false);
    connect(m_authflow_task.get(), &Task::failed, this, &YggdrasilLoginDialog::onTaskFailed);
    connect(m_authflow_task.get(), &Task::succeeded, this, &YggdrasilLoginDialog::accept);
    connect(m_authflow_task.get(), &Task::aborted, this, &YggdrasilLoginDialog::reject);
    connect(m_authflow_task.get(), &Task::status, this, &YggdrasilLoginDialog::onAuthFlowStatus);
    connect(m_authflow_task.get(), &AuthFlow::authorizeWithBrowserWithExtra, this, &YggdrasilLoginDialog::onDeviceCode);
    ui->littleSkinButton->setEnabled(false);
    m_authflow_task->start();
    ui->loginButton->setEnabled(false);
    ui->littleSkinButton->setEnabled(false);
    ui->cancelButton->setText(tr("Cancel"));
}

void YggdrasilLoginDialog::onDeviceCode(QString url, QString code, int expiresIn)
{
    QDesktopServices::openUrl(QUrl(url));
    ui->statusLabel->setText(
        tr("LittleSkin authorization code: %1\nComplete authorization in the browser. Expires in %2 seconds.").arg(code).arg(expiresIn));
}

MinecraftAccountPtr YggdrasilLoginDialog::newAccount(QWidget* parent, MinecraftAccountPtr original)
{
    YggdrasilLoginDialog dlg(parent);
    if (original) {
        dlg.m_original = original;
        const auto& config = original->accountData()->yggdrasilConfig;
        dlg.setWindowTitle(tr("Sign in again — %1").arg(original->profileName()));
        dlg.ui->presetCombo->setEnabled(false);
        dlg.ui->presetsButton->setEnabled(false);
        dlg.ui->littleSkinButton->setVisible(config.littleSkinConnect);
        dlg.ui->loginButton->setVisible(!config.littleSkinConnect);
        dlg.ui->usernameEdit->setText(original->profileName());
        dlg.ui->usernameEdit->setEnabled(!config.littleSkinConnect);
        dlg.ui->passwordEdit->setEnabled(!config.littleSkinConnect);
        dlg.ui->authServerEdit->setText(config.managedLocal ? tr("Luna Local Verification") : config.authServerUrl);
        dlg.ui->sessionServerEdit->setText(config.sessionServerUrl);
        dlg.ui->authenticateEndpointEdit->setText(config.authenticateEndpoint);
        dlg.ui->refreshEndpointEdit->setText(config.refreshEndpoint);
        dlg.ui->validateEndpointEdit->setText(config.validateEndpoint);
        dlg.ui->profileEndpointEdit->setText(config.profileEndpoint);
        dlg.ui->oauthTokenEndpointEdit->setText(config.oauthTokenEndpoint);
        for (auto* input : dlg.findChildren<QLineEdit*>()) {
            if (input != dlg.ui->usernameEdit && input != dlg.ui->passwordEdit) input->setReadOnly(true);
        }
    }
    if (dlg.exec() == QDialog::Accepted) {
        return dlg.m_account;
    }
    return nullptr;
}

int YggdrasilLoginDialog::exec()
{
    ui->usernameEdit->setFocus();
    return QDialog::exec();
}

void YggdrasilLoginDialog::onTaskFailed(QString reason)
{
    ui->statusLabel->setText(tr("Login failed: %1").arg(reason));
    ui->statusLabel->setStyleSheet("QLabel { color: red; }");
    ui->loginButton->setEnabled(true);
    ui->littleSkinButton->setEnabled(true);
    ui->loginButton->setText(tr("Login"));
}

void YggdrasilLoginDialog::onAuthFlowStatus(QString status)
{
    ui->statusLabel->setText(status);
    ui->statusLabel->setStyleSheet("");
}

void YggdrasilLoginDialog::onAuthFlowSucceeded()
{
    // AuthFlow already owns profile selection and the subsequent profile/skin
    // steps. Starting a second flow here would lose the selected step and can
    // re-authenticate an account after the original flow has completed.
    accept();
}
void YggdrasilLoginDialog::onAuthFlowAborted()
{
    ui->statusLabel->setText(tr("Login aborted"));
    ui->statusLabel->setStyleSheet("QLabel { color: orange; }");
    ui->loginButton->setEnabled(true);
    ui->littleSkinButton->setEnabled(true);
    ui->loginButton->setText(tr("Login"));
}
