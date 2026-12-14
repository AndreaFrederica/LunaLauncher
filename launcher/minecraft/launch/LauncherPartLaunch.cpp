// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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

#include "LauncherPartLaunch.h"
#include "minecraft/auth/AuthSession.h"

#include <QRegularExpression>
#include <QStandardPaths>

#include "Application.h"
#include "Commandline.h"
#include "FileSystem.h"
#include "launch/LaunchTask.h"
#include "minecraft/MinecraftInstance.h"
#ifdef Q_OS_WIN
#include <QDir>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <qt_windows.h>
#include "HardwareInfo.h"
#include "cli/ScopedUserInteraction.h"

namespace {
constexpr wchar_t gpuPreferencesKey[] = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";

LSTATUS readGpuPreference(const QString& path, QString& value)
{
    const auto name = reinterpret_cast<LPCWSTR>(path.utf16());
    DWORD bytes = 0;
    auto status = RegGetValueW(HKEY_CURRENT_USER, gpuPreferencesKey, name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        value.clear();
        return ERROR_SUCCESS;
    }
    if (status != ERROR_SUCCESS)
        return status;
    QByteArray buffer(bytes, Qt::Uninitialized);
    status = RegGetValueW(HKEY_CURRENT_USER, gpuPreferencesKey, name, RRF_RT_REG_SZ, nullptr, buffer.data(), &bytes);
    if (status == ERROR_SUCCESS)
        value = QString::fromWCharArray(reinterpret_cast<LPCWSTR>(buffer.constData()));
    return status;
}

QString withHighPerformance(const QString& value)
{
    auto fields = value.split(';', Qt::SkipEmptyParts);
    fields.removeIf([](const QString& field) {
        return field.section('=', 0, 0).trimmed().compare("GpuPreference", Qt::CaseInsensitive) == 0;
    });
    fields.append("GpuPreference=2");
    return fields.join(';') + ';';
}

LSTATUS setGpuPreference(const QString& path)
{
    QString previous;
    auto status = readGpuPreference(path, previous);
    if (status != ERROR_SUCCESS)
        return status;
    const auto value = withHighPerformance(previous);
    return RegSetKeyValueW(HKEY_CURRENT_USER, gpuPreferencesKey, reinterpret_cast<LPCWSTR>(path.utf16()), REG_SZ,
                           value.utf16(), DWORD((value.size() + 1) * sizeof(wchar_t)));
}
} // namespace
#endif

#ifdef WITH_GAMEMODE
#include "gamemode_client.h"
#endif

LauncherPartLaunch::LauncherPartLaunch(LaunchTask* parent)
    : LaunchStep(parent)
    , m_process(dynamic_cast<MinecraftInstance*>(parent->instance())->getJavaVersion().defaultsToUtf8() ? QStringConverter::Utf8 : QStringConverter::System)
{
    if (parent->instance()->settings()->get("CloseAfterLaunch").toBool()) {
        static const QRegularExpression s_settingUser(".*Setting user.+", QRegularExpression::CaseInsensitiveOption);
        std::shared_ptr<QMetaObject::Connection> connection{ new QMetaObject::Connection };
        *connection = connect(&m_process, &LoggedProcess::log, this,
                              [connection](const QStringList& lines, [[maybe_unused]] MessageLevel level) {
                                  qDebug() << lines;
                                  if (lines.filter(s_settingUser).length() != 0) {
                                      APPLICATION->closeAllWindows();
                                      disconnect(*connection);
                                  }
                              });
    }

    connect(&m_process, &LoggedProcess::log, this, &LauncherPartLaunch::logLines);
    connect(&m_process, &LoggedProcess::stateChanged, this, &LauncherPartLaunch::on_state);
}

void LauncherPartLaunch::executeTask()
{
    QString jarPath = APPLICATION->getJarPath("NewLaunch.jar");
    if (jarPath.isEmpty()) {
        const char* reason = QT_TR_NOOP("Launcher library could not be found. Please check your installation.");
        emit logLine(tr(reason), MessageLevel::Fatal);
        emitFailed(tr(reason));
        return;
    }

    auto instance = dynamic_cast<MinecraftInstance*>(m_parent->instance());

    QString legacyJarPath;
    if (instance->getLauncher() == "legacy" || instance->shouldApplyOnlineFixes()) {
        legacyJarPath = APPLICATION->getJarPath("NewLaunchLegacy.jar");
        if (legacyJarPath.isEmpty()) {
            const char* reason = QT_TR_NOOP("Legacy launcher library could not be found. Please check your installation.");
            emit logLine(tr(reason), MessageLevel::Fatal);
            emitFailed(tr(reason));
            return;
        }
    }

    m_launchScript = instance->createLaunchScript(m_session, m_targetToJoin);
    QStringList args = instance->javaArguments(m_session);
    QString allArgs = args.join(", ");
    emit logLine("Java Arguments:\n[" + m_parent->censorPrivateInfo(allArgs) + "]\n\n", MessageLevel::Launcher);

    auto javaPath = FS::ResolveExecutable(instance->settings()->get("JavaPath").toString());

#ifdef Q_OS_WIN
    auto* global = APPLICATION->settings();
    if (global->get("RecommendDiscreteGpu").toBool() && !global->get("UseDiscreteGpu").toBool() &&
        !instance->settings()->get("OverridePerformance").toBool() &&
        HardwareInfo::gpuLaunchPreference() != HardwareInfo::GpuLaunchPreference::Default) {
        const auto language = global->get("Language").toString();
        const bool chinese = (language.isEmpty() ? QLocale() : QLocale(language)).language() == QLocale::Chinese;
        const auto prompt = chinese ? QStringLiteral("检测到可切换的高性能显卡。要为使用全局设置的游戏启用高性能 GPU 吗？")
                                    : tr("A high-performance GPU is available. Enable it for games using global settings?");
        const auto later = chinese ? QStringLiteral("本次跳过") : tr("Skip this time");
        const auto enable = chinese ? QStringLiteral("启用高性能 GPU") : tr("Enable high-performance GPU");
        const auto dismiss = chinese ? QStringLiteral("关闭推荐") : tr("Turn off recommendations");
        int choice = 0;
        if (activeUserInteraction) {
            choice = activeUserInteraction->select(prompt, QJsonArray{later, enable, dismiss}).value_or(0);
        } else if (!APPLICATION->isHeadless()) {
            QMessageBox dialog(QMessageBox::Question, tr("GPU"), prompt, QMessageBox::NoButton);
            auto* skip = dialog.addButton(later, QMessageBox::RejectRole);
            auto* accept = dialog.addButton(enable, QMessageBox::AcceptRole);
            auto* disable = dialog.addButton(dismiss, QMessageBox::ActionRole);
            dialog.setDefaultButton(skip);
            dialog.exec();
            if (dialog.clickedButton() == accept) choice = 1;
            if (dialog.clickedButton() == disable) choice = 2;
        }
        if (choice == 1) global->set("UseDiscreteGpu", true);
        if (choice == 2) global->set("RecommendDiscreteGpu", false);
    }
    const auto gpuPath = QDir::toNativeSeparators(javaPath);
    QString currentPreference;
    if (!gpuPath.isEmpty() && instance->settings()->get("UseDiscreteGpu").toBool() &&
        HardwareInfo::gpuLaunchPreference() == HardwareInfo::GpuLaunchPreference::WindowsGraphicsSettings &&
        !(readGpuPreference(gpuPath, currentPreference) == ERROR_SUCCESS &&
          currentPreference.split(';').contains("GpuPreference=2", Qt::CaseInsensitive))) {
        const auto language = APPLICATION->settings()->get("Language").toString();
        const bool chinese = (language.isEmpty() ? QLocale() : QLocale(language)).language() == QLocale::Chinese;
        const auto prompt = (chinese
            ? QStringLiteral("警告：自动设置会将以下 Java 程序的 Windows 显卡偏好改为「高性能」。所有使用此路径的实例和程序都会受影响。退出游戏或关闭启动器选项后，此设置仍然有效。\n\n%1\n\n可在 Windows「设置 → 系统 → 显示 → 图形」中选择此程序，改回「让 Windows 决定」。")
            : tr("Warning: applying this change sets the Windows graphics preference for the Java executable below to High performance. It affects every instance and application using this path and persists after the game exits or the launcher option is disabled.\n\n%1\n\nTo undo it, select this executable under Windows Settings → System → Display → Graphics and choose Let Windows decide."))
            .arg(gpuPath);
        const auto launch = chinese ? QStringLiteral("直接启动") : tr("Launch without changes");
        const auto apply = chinese ? QStringLiteral("设为高性能并启动") : tr("Set high performance and launch");
        int selected = 0;
        if (activeUserInteraction) {
            selected = activeUserInteraction->select(prompt, QJsonArray{launch, apply, chinese ? QStringLiteral("取消") : tr("Cancel")}).value_or(-1);
        } else if (!APPLICATION->isHeadless()) {
            QMessageBox dialog(QMessageBox::Warning, chinese ? QStringLiteral("高性能显卡") : tr("High-performance GPU"), prompt, QMessageBox::Cancel);
            dialog.setTextFormat(Qt::PlainText);
            auto* launchButton = dialog.addButton(launch, QMessageBox::AcceptRole);
            auto* applyButton = dialog.addButton(apply, QMessageBox::ActionRole);
            dialog.setDefaultButton(launchButton);
            dialog.exec();
            selected = dialog.clickedButton() == launchButton ? 0 : dialog.clickedButton() == applyButton ? 1 : -1;
        } else {
            emit logLine(prompt, MessageLevel::Warning);
        }
        if (selected == 1) {
            const auto status = setGpuPreference(gpuPath);
            if (status != ERROR_SUCCESS) {
                emitFailed((chinese ? QStringLiteral("无法保存 Windows 显卡偏好（错误 %1）。可选择「直接启动」重试。")
                                    : tr("Could not save the Windows graphics preference (error %1). Retry with Launch without changes.")).arg(status));
                return;
            }
        } else if (selected != 0) {
            emitFailed(chinese ? QStringLiteral("已取消启动") : tr("Launch cancelled"));
            return;
        }
    }
#endif
    m_process.setProcessEnvironment(instance->createLaunchEnvironment());

    // make detachable - this will keep the process running even if the object is destroyed
    m_process.setDetachable(true);

    auto classPath = instance->getClassPath();
    classPath.prepend(jarPath);

    if (!legacyJarPath.isEmpty())
        classPath.prepend(legacyJarPath);

    auto natPath = instance->getNativePath();
#ifdef Q_OS_WIN
    natPath = FS::getPathNameInLocal8bit(natPath);
#endif
    args << "-Djava.library.path=" + natPath;

    args << "-cp";
#ifdef Q_OS_WIN
    QStringList processed;
    for (auto& item : classPath) {
        processed << FS::getPathNameInLocal8bit(item);
    }
    args << processed.join(';');
#else
    args << classPath.join(':');
#endif
    args << "org.prismlauncher.EntryPoint";

    qDebug() << args.join(' ');

    QString wrapperCommandStr = instance->getWrapperCommand().trimmed();
    if (!wrapperCommandStr.isEmpty()) {
        auto wrapperArgs = Commandline::process(wrapperCommandStr, instance->createEnvironment());
        if (wrapperArgs.isEmpty()) {
            emitFailed(tr("The wrapper command is empty."));
            return;
        }
        auto wrapperCommand = wrapperArgs.takeFirst();
        auto realWrapperCommand = QStandardPaths::findExecutable(wrapperCommand);
        if (realWrapperCommand.isEmpty()) {
            const char* reason = QT_TR_NOOP("The wrapper command \"%1\" couldn't be found.");
            emit logLine(QString(reason).arg(wrapperCommand), MessageLevel::Fatal);
            emitFailed(tr(reason).arg(wrapperCommand));
            return;
        }
        emit logLine("Wrapper command is:\n" + wrapperCommandStr + "\n\n", MessageLevel::Launcher);
        args.prepend(javaPath);
        m_process.start(realWrapperCommand, wrapperArgs + args);
    } else {
        m_process.start(javaPath, args);
    }

#ifdef WITH_GAMEMODE
    if (instance->settings()->get("EnableFeralGamemode").toBool() && APPLICATION->capabilities() & Application::SupportsGameMode) {
        auto pid = m_process.processId();
        if (pid > 0) {
            gamemode_request_start_for(static_cast<pid_t>(pid));
        }
    }
#endif
}

void LauncherPartLaunch::on_state(LoggedProcess::State state)
{
    const auto failureReason = [this]() {
        if (m_session && m_session->unifiedPass) {
            switch (static_cast<quint32>(m_process.exitCode())) {
                case 0x80000000u: return tr("The UnifiedPass client reported an unknown error.");
                case 0x80000001u: return tr("UnifiedPass rejected the server ID. Check the account settings.");
                case 0x80000002u: return tr("UnifiedPass could not connect. Check your network connection.");
            }
        }
        return tr("Game crashed.");
    };
    switch (state) {
        case LoggedProcess::FailedToStart: {
            const auto reason = tr("Could not launch Minecraft: %1").arg(m_process.errorString());
            emit logLine(reason, MessageLevel::Fatal);
            emitFailed(reason);
            return;
        }
        case LoggedProcess::Aborted:
        case LoggedProcess::Crashed: {
            m_parent->setGameExitCode(m_process.exitCode());
            m_parent->setPid(-1);
            m_parent->instance()->setMinecraftRunning(false);
            if (m_parent->wasAbortedByUser())
                emitAborted();
            else
                emitFailed(failureReason());
            return;
        }
        case LoggedProcess::Finished: {
            auto instance = m_parent->instance();
            if (instance->settings()->get("CloseAfterLaunch").toBool())
                APPLICATION->showMainWindow();

            m_parent->setPid(-1);
            m_parent->instance()->setMinecraftRunning(false);
            // if the exit code wasn't 0, report this as a crash
            auto exitCode = m_process.exitCode();
            m_parent->setGameExitCode(exitCode);
            if (m_parent->wasAbortedByUser()) {
                emitAborted();
                return;
            }
            if (exitCode != 0) {
                emitFailed(failureReason());
                return;
            }
            // FIXME: make this work again
            //  m_postlaunchprocess.processEnvironment().insert("INST_EXITCODE", QString(exitCode));
            //  run post-exit
            emitSucceeded();
            break;
        }
        case LoggedProcess::Running:
            emit logLine(QString("Minecraft process ID: %1\n\n").arg(m_process.processId()), MessageLevel::Launcher);
            m_parent->setPid(m_process.processId());
            // send the launch script to the launcher part
            m_process.write(m_launchScript.toUtf8());

            mayProceed = true;
            emit readyForLaunch();
            break;
        default:
            break;
    }
}

void LauncherPartLaunch::setWorkingDirectory(const QString& wd)
{
    m_process.setWorkingDirectory(wd);
}

void LauncherPartLaunch::proceed()
{
    if (mayProceed) {
        m_parent->instance()->setMinecraftRunning(true);
        QString launchString("launch\n");
        m_process.write(launchString.toUtf8());
        mayProceed = false;
    }
}

bool LauncherPartLaunch::abort()
{
    if (mayProceed) {
        mayProceed = false;
        QString launchString("abort\n");
        m_process.write(launchString.toUtf8());
    } else {
        auto state = m_process.state();
        if (state == LoggedProcess::Running || state == LoggedProcess::Starting) {
            m_process.kill();
        }
    }
    return true;
}
