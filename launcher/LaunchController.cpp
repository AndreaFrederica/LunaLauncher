// SPDX-License-Identifier: GPL-3.0-only
/*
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

#include "minecraft/auth/LocalIdentity.h"
#include <QMessageBox>
#include "LaunchController.h"
#include <QCheckBox>
#include <QRegularExpression>
#include <QTimer>
#include "cli/ScopedUserInteraction.h"
#include "Application.h"
#include "launch/steps/PrintServers.h"
#include "minecraft/auth/AccountData.h"
#include "minecraft/auth/AccountList.h"
#include "minecraft/auth/LocalYggdrasil.h"
#include "server/ServerLaunchTask.h"

#include "ui/InstanceWindow.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/MSALoginDialog.h"
#include "ui/dialogs/UnifiedPassLoginDialog.h"
#include "ui/dialogs/YggdrasilLoginDialog.h"
#include "ui/dialogs/ProfileSelectDialog.h"
#include "ui/dialogs/ProfileSetupDialog.h"
#include "ui/dialogs/ProgressDialog.h"

#include <QInputDialog>
#include <QList>
#include <QPushButton>
#include <utility>

#include "BuildConfig.h"
#include "JavaCommon.h"
#include "launch/steps/TextPrint.h"
#include "tasks/Task.h"
#include "ui/dialogs/ChooseOfflineNameDialog.h"

namespace {
QString offlineTitle(const AuthNetworkError& reason)
{
    return reason.kind == AuthNetworkError::Kind::Network ? LaunchController::tr("Network connection failed")
                                                          : LaunchController::tr("Authentication service unavailable");
}
}  // namespace

LaunchController::LaunchController() = default;

void LaunchController::executeTask()
{
    if (!m_instance) {
        emitFailed(tr("No instance specified!"));
        return;
    }

    if (m_instance->storeReadOnly()) {
        emitFailed(tr("Cannot launch an instance in a read-only store."));
        return;
    }
    if (!JavaCommon::checkJVMArgs(m_instance->settings()->get("JvmArgs").toString(), m_parentWidget, !m_headless)) {
        emitFailed(tr("Invalid Java arguments specified. Please fix this first."));
        return;
    }

    if (m_instance->traits().contains("server")) {
        m_session = std::make_shared<AuthSession>();
        m_session->launchMode = LaunchMode::Offline;
        m_session->MakeOffline("Server");
        launchInstance();
        return;
    }

    login();
}

void LaunchController::decideAccount()
{
    if (m_accountToUse) {
        return;
    }

    // Select the account to use. If the instance has a specific account set, that will be used. Otherwise, the default account will be used
    auto* accounts = APPLICATION->accounts();
    const auto instanceAccountId = m_instance->settings()->get("InstanceAccountId").toString();
    if (m_instance->settings()->get("UseAccountForInstance").toBool()) {
        m_accountToUse = accounts->resolveAccount(instanceAccountId);
        if (!m_accountToUse) {
            m_invalidAccountBinding = true;
            return;
        }
    } else {
        m_accountToUse = accounts->defaultAccount();
    }

    if (!m_forceLocalYggdrasil && !accounts->anyAccountIsValid()) {
        if (m_headless)
            return;
        // Tell the user they need to log in at least one account in order to play.
        auto reply = CustomMessageBox::selectable(m_parentWidget, tr("No Accounts"),
                                                  tr("In order to play Minecraft, you must have at least one Microsoft "
                                                     "account which owns Minecraft logged in. "
                                                     "Would you like to open the account manager to add an account now?"),
                                                  QMessageBox::Information, QMessageBox::Yes | QMessageBox::No)
                         ->exec();

        if (reply == QMessageBox::Yes) {
            // Open the account manager.
            APPLICATION->ShowGlobalSettings(m_parentWidget, "accounts");
        } else if (reply == QMessageBox::No) {
            // Do not open "profile select" dialog.
            return;
        }
    }

    if (!m_accountToUse) {
        if (m_headless)
            return;
        // If no default account is set, ask the user which one to use.
        ProfileSelectDialog selectDialog(tr("Which account would you like to use?"), ProfileSelectDialog::GlobalDefaultCheckbox,
                                         m_parentWidget);

        selectDialog.exec();

        // Launch the instance with the selected account.
        m_accountToUse = selectDialog.selectedAccount();

        // If the user said to use the account as default, do that.
        if (selectDialog.useAsGlobalDefault() && m_accountToUse) {
            accounts->setDefaultAccount(m_accountToUse);
        }
    }
}

LaunchDecision LaunchController::decideLaunchMode()
{
    if (!m_accountToUse || m_wantedLaunchMode == LaunchMode::Demo) {
        m_actualLaunchMode = LaunchMode::Demo;
        return LaunchDecision::Continue;
    }

    const auto* accounts = APPLICATION->accounts();

    const bool developer = accounts->isDeveloperAccountAllowed(*m_accountToUse);
    if (!developer && m_accountToUse->accountType() != AccountType::MSA) {
        // Ownership and the player identity have independent refresh lifecycles.
        auto owner = accounts->defaultAccount();
        if (!owner || !owner->ownsMinecraft()) {
            owner = nullptr;
            for (int i = 0; i < accounts->count(); ++i) {
                auto candidate = accounts->at(i);
                if (candidate->ownsMinecraft()) {
                    owner = candidate;
                    if (candidate->accountState() == AccountState::Online)
                        break;
                }
            }
        }
        if (!owner) {
            m_actualLaunchMode = LaunchMode::Demo;
            return LaunchDecision::Continue;
        }
        const auto decision = checkLaunchAccount(owner);
        if (decision != LaunchDecision::Continue)
            return decision;
        if (!owner->ownsMinecraft() || owner->accountState() != AccountState::Online) {
            setDetails(tr("Sign in with a Microsoft account that owns Minecraft before using another account."));
            return LaunchDecision::Abort;
        }
    }
    if (m_forceLocalYggdrasil || m_wantedLaunchMode == LaunchMode::Offline) {
        m_actualLaunchMode = m_forceLocalYggdrasil ? LaunchMode::Normal : LaunchMode::Offline;
        return LaunchDecision::Continue;
    }
    if (!developer && m_accountToUse->accountType() == AccountType::MSA && !m_accountToUse->ownsMinecraft()) {
        m_actualLaunchMode = LaunchMode::Demo;
        return LaunchDecision::Continue;
    }
    if (m_accountToUse->accountType() == AccountType::Offline) {
        m_actualLaunchMode = LaunchMode::Normal;
        return LaunchDecision::Continue;
    }
    return checkLaunchAccount(m_accountToUse);
}

LaunchDecision LaunchController::checkLaunchAccount(MinecraftAccountPtr accountToCheck)
{
    auto state = accountToCheck->accountState();
    const bool needsRefresh = m_wantedLaunchMode == LaunchMode::Normal &&
                              (state == AccountState::Offline || accountToCheck->shouldRefresh());
    if (state == AccountState::Unchecked || state == AccountState::Errored || needsRefresh) {
        accountToCheck->refresh();
        state = AccountState::Working;
    }

    if (state == AccountState::Working) {
        // refresh is in progress, we need to wait for it to finish to proceed.
        auto task = accountToCheck->currentTask();
        if (m_headless) {
            if (!task) {
                setDetails(tr("Account refresh task is unavailable."));
                return LaunchDecision::Abort;
            }
            QEventLoop loop;
            QTimer cancellation;
            bool cancelled = false;
            m_authTask = task.get();
            m_authCancelled = false;
            emit abortStatusChanged(canAbort());
            setStatus(tr("Refreshing account…"));
            connect(task.get(), &Task::status, &loop, [this](const QString& status) { setStatus(status); });
            connect(task.get(), &Task::details, &loop, [this](const QString& details) { setDetails(details); });
            cancellation.setInterval(100);
            connect(&cancellation, &QTimer::timeout, &loop, [&] {
                if (m_authCancelled || (activeInteractionCancellation && activeInteractionCancellation())) {
                    cancelled = true;
                    // AuthFlow implements abort even though its generic Task
                    // abortability flag is not set.
                    if (!task->isFinished()) task->abort();
                    loop.quit();
                }
            });
            connect(task.get(), &Task::finished, &loop, &QEventLoop::quit);
            cancellation.start();
            // ProgressDialog starts pending tasks in the GUI path. The headless
            // path must do the same before waiting for their completion.
            if (!task->isFinished() && !task->isRunning())
                task->start();
            if (!task->isFinished())
                loop.exec();
            m_authTask = nullptr;
            emit abortStatusChanged(canAbort());
            if (cancelled || m_authCancelled) return LaunchDecision::Abort;
        } else {
            ProgressDialog progDialog(m_parentWidget);
            progDialog.showSkipButton();
            progDialog.execWithTask(task.get());
        }

        if (task->getState() == State::AbortedByUser) {
            return LaunchDecision::Abort;
        }

        state = accountToCheck->accountState();
    }

    QString reauthReason;
    switch (state) {
        case AccountState::Errored:
            reauthReason = tr("An error occurred while refreshing '%1'").arg(accountToCheck->profileName());
            break;
        case AccountState::Expired:
            reauthReason = tr("'%1' has expired and needs to be reauthenticated").arg(accountToCheck->profileName());
            break;
        case AccountState::Disabled:
            reauthReason = tr("The launcher's client identification has changed");
            break;
        case AccountState::Gone:
            reauthReason = tr("'%1' no longer exists on the servers").arg(accountToCheck->profileName());
            break;
        case AccountState::Offline:
            if (accountToCheck != m_accountToUse) {
                setDetails(tr("Microsoft ownership verification failed. Please sign in again."));
                return LaunchDecision::Abort;
            }
            if (accountToCheck->isThirdParty()) {
                setDetails(accountToCheck->accountData()->errorString);
                if (!m_headless)
                    QMessageBox::warning(m_parentWidget, tr("Third-party account unavailable"), accountToCheck->accountData()->errorString);
                return LaunchDecision::Abort;
            }
            // The ownership check can use a different account than the player.
            // Keep the cause on this launch, not on the selected account.
            m_session->offlineReason = accountToCheck->accountData()->offlineReason;
            setDetails(m_session->offlineReason.description());
            m_actualLaunchMode = LaunchMode::Offline;
            return LaunchDecision::Continue;
        default:
            m_actualLaunchMode =
                state == AccountState::Online && m_wantedLaunchMode == LaunchMode::Normal ? LaunchMode::Normal : LaunchMode::Offline;
            return LaunchDecision::Continue;  // All good to go
    }

    if (!property("localDeviceAttempted").toBool() && accountToCheck->accountType() == AccountType::Yggdrasil && accountToCheck->accountData()->yggdrasilConfig.managedLocal) {
        setProperty("localDeviceAttempted", true);
        if (LocalIdentity::renew(*accountToCheck->accountData(), m_parentWidget)) {
            accountToCheck->refresh();
            return LaunchDecision::Undecided;
        }
    }
    if (reauthenticateAccount(accountToCheck, reauthReason)) {
        return LaunchDecision::Undecided;
    }

    return LaunchDecision::Abort;
}

bool LaunchController::askPlayDemo() const
{
    if (m_headless)
        return headlessConfirm(tr("This account cannot play the full game. Play the Minecraft demo?"));
    QMessageBox box(m_parentWidget);
    box.setWindowTitle(tr("Play demo?"));
    QString text;
    if (!m_accountToUse || m_accountToUse->accountType() != AccountType::MSA) {
        text = tr("A Microsoft account that owns Minecraft: Java Edition is required to launch the full game.\n"
                  "Open Account Manager and sign in with Microsoft, then try again.");
    } else {
        text = tr("This Microsoft account does not own Minecraft.\n"
                  "You need to purchase the game first to play the full version.");
    }
    text += tr("\n\nDo you want to play the demo?");
    box.setText(text);
    box.setIcon(QMessageBox::Warning);
    const auto* demoButton = box.addButton(tr("Play Demo"), QMessageBox::ButtonRole::YesRole);
    auto* cancelButton = box.addButton(tr("Cancel"), QMessageBox::ButtonRole::NoRole);
    box.setDefaultButton(cancelButton);

    box.exec();
    return box.clickedButton() == demoButton;
}

QString LaunchController::askOfflineName(const QString& playerName, bool* ok) const
{
    if (ok != nullptr) {
        *ok = false;
    }

    QString message;
    switch (m_actualLaunchMode) {
        case LaunchMode::Normal:
            Q_ASSERT(false);
            return "";
        case LaunchMode::Demo:
            message = tr("Choose your demo mode player name");
            break;
        case LaunchMode::Offline:
            if (m_wantedLaunchMode == LaunchMode::Normal) {
                message = m_session->offlineReason.description() + QStringLiteral("\n\n");
            }
            message += tr("Choose your offline mode player name");
            break;
    }

    const QString lastOfflinePlayerName = APPLICATION->settings()->get("LastOfflinePlayerName").toString();
    QString usedname = lastOfflinePlayerName.isEmpty() ? playerName : lastOfflinePlayerName;

    if (m_headless) {
        if (!m_offlineName.isEmpty()) {
            if (ok)
                *ok = true;
            return m_offlineName;
        }
        if (activeUserInteraction) {
            const auto value = activeUserInteraction->input(message, false);
            if (value && QRegularExpression("^[A-Za-z0-9_]{1,16}$").match(*value).hasMatch()) {
                APPLICATION->settings()->set("LastOfflinePlayerName", *value);
                if (ok) *ok = true;
                return *value;
            }
        }
        return {};
    }

    ChooseOfflineNameDialog dialog(message, m_parentWidget);
    const bool fallback = m_actualLaunchMode == LaunchMode::Offline && m_wantedLaunchMode == LaunchMode::Normal;
    dialog.setWindowTitle(fallback ? offlineTitle(m_session->offlineReason) : tr("Player name"));
    dialog.setUsername(usedname);
    if (dialog.exec() != QDialog::Accepted) {
        return {};
    }

    usedname = dialog.getUsername();
    APPLICATION->settings()->set("LastOfflinePlayerName", usedname);

    if (ok != nullptr) {
        *ok = true;
    }
    return usedname;
}

void LaunchController::login()
{
    decideAccount();
    if (m_invalidAccountBinding) {
        emitFailed(tr("Instance account missing or ambiguous. Select it again."));
        return;
    }

    if (m_forceLocalYggdrasil && !m_accountToUse) {
        emitFailed(tr("Select an account with a cached profile before using Enhanced Offline Mode."));
        return;
    }

    if (!m_forceLocalYggdrasil && m_headless && !m_accountToUse && m_wantedLaunchMode != LaunchMode::Offline && m_wantedLaunchMode != LaunchMode::Demo) {
        emitFailed(tr("A Microsoft account that owns Minecraft: Java Edition is required to launch this instance. "
                      "Open Account Manager and sign in with Microsoft, then try again."));
        return;
    }

    m_session = std::make_shared<AuthSession>();
    {
        LaunchDecision decision = decideLaunchMode();
        while (decision == LaunchDecision::Undecided) {
            decision = decideLaunchMode();
        }
        if (decision == LaunchDecision::Abort) {
            if (m_headless && !getDetails().isEmpty() && !m_authCancelled)
                emitFailed(getDetails());
            else
                emitAborted();
            return;
        }
    }

    if (m_actualLaunchMode == LaunchMode::Demo) {
        if (m_wantedLaunchMode == LaunchMode::Demo || askPlayDemo()) {
            bool ok = false;
            auto name = askOfflineName("Player", &ok);
            if (ok) {
                m_session->MakeDemo(name, MinecraftAccount::uuidFromUsername(name).toString(QUuid::Id128));
                launchInstance();
                return;
            }
        }

        if (m_wantedLaunchMode == LaunchMode::Normal) {
            emitFailed(tr("A Microsoft account that owns Minecraft: Java Edition is required to launch the full game. "
                          "Open Account Manager and sign in with Microsoft, then try again."));
        } else {
            emitFailed(tr("No account selected for launch"));
        }
        return;
    }

    m_session->launchMode = m_actualLaunchMode;
    m_accountToUse->fillSession(m_session);

    if (m_forceLocalYggdrasil) {
        if (m_accountToUse->accountType() == AccountType::Offline) {
            emitFailed(tr("Enhanced Offline Mode requires a cached Microsoft or Yggdrasil account."));
            return;
        }
        QString error;
        if (!LocalYggdrasil::instance().createAccountSession(*m_accountToUse->accountData(), m_session, error)) {
            emitFailed(error);
            return;
        }
        launchInstance();
        return;
    }

    if (m_accountToUse->accountType() != AccountType::Offline) {
        if (m_actualLaunchMode == LaunchMode::Normal && !m_accountToUse->hasProfile()) {
            if (m_headless) {
                emitFailed(tr("The account does not have a Minecraft profile. Set up the profile before launching."));
                return;
            }
            // Now handle setting up a profile name here...
            if (ProfileSetupDialog dialog(m_accountToUse, m_parentWidget); dialog.exec() != QDialog::Accepted) {
                emitAborted();
                return;
            }
        }

        if (m_actualLaunchMode == LaunchMode::Offline && m_accountToUse->accountType() != AccountType::Offline) {
            auto& local = LocalYggdrasil::instance();
            if (m_wantedLaunchMode == LaunchMode::Normal && local.hasAccountSnapshot(*m_accountToUse->accountData())) {
                bool useLocal = false;
                const auto message = m_session->offlineReason.description() + QStringLiteral("\n\n") +
                    tr("Local authentication keeps your Minecraft UUID, name and cached skin/cape. "
                       "You can play locally or on servers configured to trust this service. "
                       "Other online servers still require official authentication.\n\nLast verified: %1")
                    .arg(m_accountToUse->accountData()->officialVerifiedAt.toLocalTime().toString(Qt::ISODate));
                if (m_headless) {
                    const auto choice = activeUserInteraction ? activeUserInteraction->select(message,
                        QJsonArray{ tr("Use Local Authentication"), tr("Traditional Offline Mode"), tr("Cancel") }) : std::nullopt;
                    if (!choice || *choice == 2) {
                        emitAborted();
                        return;
                    }
                    useLocal = *choice == 0;
                } else {
                    QMessageBox box(QMessageBox::Question, offlineTitle(m_session->offlineReason), message, QMessageBox::NoButton, m_parentWidget);
                    auto* localButton = box.addButton(tr("Use Local Authentication"), QMessageBox::AcceptRole);
                    auto* offlineButton = box.addButton(tr("Traditional Offline Mode"), QMessageBox::ActionRole);
                    box.addButton(QMessageBox::Cancel);
                    box.setDefaultButton(localButton);
                    box.exec();
                    useLocal = box.clickedButton() == localButton;
                    if (!useLocal && box.clickedButton() != offlineButton) {
                        emitAborted();
                        return;
                    }
                }
                if (useLocal) {
                    QString error;
                    if (!local.createAccountSession(*m_accountToUse->accountData(), m_session, error)) {
                        emitFailed(error);
                        return;
                    }
                    m_actualLaunchMode = LaunchMode::Normal;
                    launchInstance();
                    return;
                }
            }
            bool ok = false;
            QString name = m_offlineName;
            if (name.isEmpty()) {
                name = askOfflineName(m_session->player_name, &ok);
                if (!ok) {
                    emitAborted();
                    return;
                }
            }
            m_session->MakeOffline(name);
        }
    }

    launchInstance();
}

bool LaunchController::reauthenticateAccount(const MinecraftAccountPtr& account, const QString& reason)
{
    if (m_headless) {
        if (m_reauthenticateHandler) {
            const auto replacement = m_reauthenticateHandler(account, reason);
            if (replacement) {
                if (account == m_accountToUse)
                    m_accountToUse = replacement;
                return true;
            }
        }
        setDetails(reason);
        return false;
    }
    auto button = QMessageBox::warning(
        m_parentWidget, tr("Account refresh failed"), tr("%1. Do you want to reauthenticate this account?").arg(reason),
        QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No, QMessageBox::StandardButton::Yes);
    if (button != QMessageBox::StandardButton::Yes)
        return false;
    MinecraftAccountPtr newAccount;
    switch (account->accountType()) {
        case AccountType::MSA: newAccount = MSALoginDialog::newAccount(m_parentWidget); break;
        case AccountType::Yggdrasil: newAccount = YggdrasilLoginDialog::newAccount(m_parentWidget, account); break;
        case AccountType::UnifiedPass: newAccount = UnifiedPassLoginDialog::newAccount(m_parentWidget, account); break;
        case AccountType::Offline: return false;
    }
    if (!newAccount)
        return false;
    if (!APPLICATION->accounts()->replaceAuthenticatedAccount(account, newAccount)) {
        QMessageBox::warning(m_parentWidget, tr("Account refresh failed"), tr("Please sign in with the original account."));
        return false;
    }
    if (m_accountToUse == account)
        m_accountToUse = newAccount;
    return true;
}

void LaunchController::launchInstance()
{
    Q_ASSERT(m_instance != nullptr);
    Q_ASSERT(m_session.get() != nullptr);

    if (!m_instance->reloadSettings()) {
        if (!m_headless)
            QMessageBox::critical(m_parentWidget, tr("Error!"), tr("Couldn't load the instance profile."));
        emitFailed(tr("Couldn't load the instance profile."));
        return;
    }

    if (m_instance->traits().contains("server")) {
        if (m_launcher) {
            if (auto* oldServerTask = dynamic_cast<ServerLaunchTask*>(m_launcher); oldServerTask && oldServerTask->canStop()) {
                if (!oldServerTask->stop(false))
                    oldServerTask->stop(true);
            }
        }

        auto* serverTask = dynamic_cast<ServerLaunchTask*>(m_instance->createLaunchTask(m_session, m_targetToJoin));
        if (!serverTask) {
            emitFailed(tr("Couldn't create server launch task."));
            return;
        }

        m_launcher = serverTask;

        const auto* console = qobject_cast<InstanceWindow*>(m_parentWidget);
        const auto showConsole = m_instance->settings()->get("ShowConsole").toBool();
        if (!m_headless && !console && showConsole) {
            APPLICATION->showInstanceWindow(m_instance);
        }

        connect(serverTask, &ServerLaunchTask::succeeded, this, &LaunchController::onSucceeded);
        connect(serverTask, &ServerLaunchTask::failed, this, &LaunchController::onFailed);
        serverTask->start();
        return;
    }

    m_launcher = m_instance->createLaunchTask(m_session, m_targetToJoin);
    if (!m_launcher) {
        emitFailed(tr("Couldn't instantiate a launcher."));
        return;
    }

    const auto logModel = m_launcher->getLogModel();
    connect(logModel.get(), &QAbstractItemModel::rowsInserted, this, [this, logModel](const QModelIndex&, int first, int last) {
        for (int row = first; row <= last; ++row)
            emit logLine(logModel->data(logModel->index(row, 0), Qt::DisplayRole).toString());
    });

    const auto* console = qobject_cast<InstanceWindow*>(m_parentWidget);
    const auto showConsole = m_instance->settings()->get("ShowConsole").toBool();
    if (!m_headless && !console && showConsole) {
        APPLICATION->showInstanceWindow(m_instance);
    }
    connect(m_launcher, &LaunchTask::readyForLaunch, this, &LaunchController::readyForLaunch);
    connect(m_launcher, &LaunchTask::succeeded, this, &LaunchController::onSucceeded);
    connect(m_launcher, &LaunchTask::failed, this, &LaunchController::onFailed);
    connect(m_launcher, &LaunchTask::aborted, this, [this] { emitAborted(); });
    connect(m_launcher, &LaunchTask::requestProgress, this, &LaunchController::onProgressRequested);

    // Prepend Online and Auth Status
    QString online_mode;
    if (m_actualLaunchMode == LaunchMode::Normal) {
        online_mode = "online";

        // Prepend Server Status
        const QStringList servers = { "login.microsoftonline.com", "session.minecraft.net", "textures.minecraft.net", "api.mojang.com" };

        m_launcher->prependStep(makeShared<PrintServers>(m_launcher, servers));
    } else {
        online_mode = m_actualLaunchMode == LaunchMode::Demo ? "demo" : "offline";
    }

    m_launcher->prependStep(makeShared<TextPrint>(m_launcher, "Launched instance in " + online_mode + " mode\n", MessageLevel::Launcher));

    // Prepend Version
    {
        auto versionString = QString("%1 version: %2 (%3)")
                                 .arg(BuildConfig.LAUNCHER_DISPLAYNAME, BuildConfig.printableVersionString(), BuildConfig.BUILD_PLATFORM);
        m_launcher->prependStep(makeShared<TextPrint>(m_launcher, versionString + "\n", MessageLevel::Launcher));
    }
    m_launcher->start();
}

void LaunchController::readyForLaunch()
{
    if (!m_profiler) {
        m_launcher->proceed();
        emit gameStarted(m_launcher->pid());
        return;
    }

    if (m_headless) {
        QString error;
        if (!m_profiler->check(&error)) { m_launcher->abort(); emitFailed(error); return; }
        auto profiler = m_profiler->createProfiler(m_launcher->instance(), this);
        connect(profiler, &BaseProfiler::readyToLaunch, this, [this, profiler](const QString& message) {
            if (!headlessConfirm(tr("Profiler is ready. Configure it, then continue to launch.\n%1").arg(message))) {
                profiler->abortProfiling(); m_launcher->abort(); emitAborted(); return;
            }
            m_launcher->proceed(); emit gameStarted(m_launcher->pid());
        });
        connect(profiler, &BaseProfiler::abortLaunch, this, [this](const QString& message) { m_launcher->abort(); emitFailed(message); });
        profiler->beginProfiling(m_launcher);
        return;
    }

    QString error;
    if (!m_profiler->check(&error)) {
        m_launcher->abort();
        emitFailed("Profiler startup failed!");
        QMessageBox::critical(m_parentWidget, tr("Error!"), tr("Profiler check for %1 failed: %2").arg(m_profiler->name(), error));
        return;
    }
    BaseProfiler* profilerInstance = m_profiler->createProfiler(m_launcher->instance(), this);

    connect(profilerInstance, &BaseProfiler::readyToLaunch, this, [this](const QString& message) {
        QMessageBox msg(m_parentWidget);
        msg.setText(tr("The game launch is delayed until you press the "
                       "button. This is the right time to setup the profiler, as the "
                       "profiler server is running now.\n\n%1")
                        .arg(message));
        msg.setWindowTitle(tr("Waiting."));
        msg.setIcon(QMessageBox::Information);
        msg.setCheckBox(new QCheckBox(tr("Disable profiler on next launch"), &msg));
        msg.addButton(tr("&Launch"), QMessageBox::AcceptRole);
        msg.exec();
        if (msg.checkBox()->isChecked())
            m_launcher->instance()->settings()->set("Profiler", "");
        m_launcher->proceed();
    });
    connect(profilerInstance, &BaseProfiler::abortLaunch, this, [this](const QString& message) {
        QMessageBox msg;
        msg.setText(tr("Couldn't start the profiler: %1").arg(message));
        msg.setWindowTitle(tr("Error"));
        msg.setIcon(QMessageBox::Critical);
        msg.addButton(QMessageBox::Ok);
        msg.setModal(true);
        msg.exec();
        m_launcher->abort();
        emitFailed("Profiler startup failed!");
    });
    profilerInstance->beginProfiling(m_launcher);
}

void LaunchController::onSucceeded()
{
    emitSucceeded();
}

void LaunchController::onFailed(QString reason)
{
    if (!m_headless && !(m_launcher && m_launcher->wasAbortedByUser()) && m_instance->settings()->get("ShowConsoleOnError").toBool()) {
        APPLICATION->showInstanceWindow(m_instance, "console");
    }
    emitFailed(std::move(reason));
}

void LaunchController::onProgressRequested(Task* task) const
{
    if (m_headless) {
        m_launcher->proceed();
        return;
    }
    ProgressDialog progDialog(m_parentWidget);
    progDialog.showSkipButton();
    m_launcher->proceed();
    progDialog.execWithTask(task);
}

bool LaunchController::canAbort() const
{
    if (m_headless)
        return m_authTask || (m_launcher && m_launcher->canAbort());
    return Task::canAbort();
}

QList<Task*> LaunchController::getSubTasks() const
{
    QList<Task*> tasks;
    if (m_authTask) tasks.append(m_authTask);
    if (m_launcher) tasks.append(m_launcher);
    return tasks;
}

bool LaunchController::abort()
{
    if (m_headless && m_authTask) {
        m_authCancelled = true;
        if (!m_authTask->isFinished()) m_authTask->abort();
        return true;
    }
    if (!m_launcher) {
        return true;
    }
    if (!m_launcher->canAbort()) {
        return false;
    }
    if (m_headless)
        return m_launcher->abort();
    auto response = CustomMessageBox::selectable(m_parentWidget, tr("Kill Minecraft?"),
                                                 tr("This can cause the instance to get corrupted and should only be used if Minecraft "
                                                    "is frozen for some reason"),
                                                 QMessageBox::Question, QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes)
                        ->exec();
    if (response == QMessageBox::Yes) {
        return m_launcher->abort();
    }
    return false;
}
