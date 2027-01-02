// SPDX-FileCopyrightText: 2022 Sefa Eyeoglu <contact@scrumplex.net>
//
// SPDX-License-Identifier: GPL-3.0-only AND Apache-2.0

/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2022 Lenny McLennington <lenny@sneed.church>
 *  Copyright (C) 2022 Tayou <git@tayou.org>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *  Copyright (C) 2023 Rachel Powers <508861+Ryex@users.noreply.github.com>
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

#include "StartupDiagnostics.h"
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif
#include "Application.h"
#include "DeveloperMode.h"
#include "FileOperationPool.h"
#include <QThread>
#include <utility>
#include "LauncherDataPath.h"

// Qt's bundled rcc emits this probe when resources are compressed with zstd.
// Some MSVC Qt distributions omit the private export, while the generated
// resources still reference it. Keep the probe available in the launcher so
// CLI and GUI link consistently with that Qt build.
unsigned char qResourceFeatureZstd()
{
    return 1;
}
#include "BuildConfig.h"

#include <QDirIterator>
#include <QFontDatabase>

#include "DataMigrationTask.h"
#include "Filter.h"
#include "java/JavaInstallList.h"
#include "launch/LaunchTask.h"
#include "meta/MetadataProvider.h"
#include "minecraft/MirrorDownload.h"
#include "minecraft/update/AssetUpdateTask.h"
#include "modplatform/ModApiMirror.h"
#include "net/Aria2Manager.h"
#include "net/PasteUpload.h"
#include "net/LunaDownloadLibrary.h"
#include "tasks/Task.h"
#include "tools/GenericProfiler.h"
#include "ui/InstanceWindow.h"
#include "ui/MainWindow.h"
#include "ui/ToolTipFilter.h"
#include "ui/ViewLogWindow.h"

#include "ui/dialogs/ProgressDialog.h"
#include "ui/instanceview/AccessibleInstanceView.h"

#include "ui/pages/BasePageProvider.h"
#include "ui/pages/global/APIPage.h"
#include "ui/pages/global/YggdrasilPage.h"
#include "ui/pages/global/AssetsPage.h"
#include "ui/pages/global/AccountListPage.h"
#include "ui/pages/global/AppearancePage.h"
#include "ui/pages/global/Aria2Page.h"
#include "ui/pages/global/AuthlibInjectorPage.h"
#include "ui/pages/global/ExternalToolsPage.h"
#include "ui/pages/global/JavaPage.h"
#include "ui/pages/global/LanguagePage.h"
#include "ui/pages/global/LauncherPage.h"
#include "ui/pages/global/InstanceStoresPage.h"
#include "ui/pages/global/MinecraftPage.h"
#include "ui/pages/global/Nide8AuthPage.h"
#include "ui/pages/global/LunaDownloadPage.h"
#include "ui/pages/global/ProxyPage.h"
#include "ui/pages/global/TerracottaPage.h"
#include "ui/pages/global/YukariConnectPage.h"

#include "ui/setupwizard/AutoJavaWizardPage.h"
#include "ui/setupwizard/JavaWizardPage.h"

#include <QElapsedTimer>
#include "modplatform/jsapi/JSExternalLauncherRecognizer.h"
#include "ui/setupwizard/LanguageWizardPage.h"
#include "ui/setupwizard/LoginWizardPage.h"
#include "ui/setupwizard/PasteWizardPage.h"
#include "ui/setupwizard/SetupWizard.h"
#include "ui/setupwizard/ThemeWizardPage.h"

#include "ui/dialogs/CustomMessageBox.h"

#include "ui/pagedialog/PageDialog.h"

#include "ui/themes/ThemeManager.h"

#include "ApplicationMessage.h"
#include "server/ServerInstance.h"

#include <algorithm>
#include <iostream>
#include <mutex>

#include <QAccessible>
#include <QCommandLineParser>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QLibraryInfo>
#include <QList>
#include <QLocale>
#include <QLocalServer>
#include <QTimer>
#include <QNetworkAccessManager>
#include <QStringList>
#include <QStringLiteral>
#include <QStyleFactory>
#include <QTranslator>
#include <QWindow>

#include "InstanceList.h"
#include "InstanceStore.h"
#include "VanillaCompatibleProvider.h"
#include "MTPixmapCache.h"

#include <minecraft/auth/AccountList.h>
#include "icons/IconList.h"
#include "net/HttpMetaCache.h"

#include "updater/ExternalUpdater.h"
#include "updater/prismupdater/AppImageUpdate.h"
#include "updater/prismupdater/LinuxPortable.h"

#include "tools/JProfiler.h"
#include "tools/JVisualVM.h"
#include "tools/MCEditTool.h"

#include "settings/INISettingsObject.h"
#include "settings/INIFile.h"
#include "settings/Setting.h"

#include "meta/Index.h"
#include "translations/TranslationsModel.h"
#include "LauncherResources.h"

#include <DesktopServices.h>
#include <FileSystem.h>
#include <LocalPeer.h>

#include <stdlib.h>
#include "SysInfo.h"

#ifdef Q_OS_LINUX
#include <dlfcn.h>
#include "LibraryUtils.h"
#ifdef WITH_GAMEMODE
#include "gamemode_client.h"
#endif
#endif

#if defined(Q_OS_LINUX)
#include <sys/statvfs.h>
#endif

#if defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)
#include <sys/mount.h>
#include <sys/types.h>
#endif

#if defined(Q_OS_MAC) && defined(SPARKLE_ENABLED)
#include "updater/MacSparkleUpdater.h"
#else
#include "updater/PrismExternalUpdater.h"
#endif

#if defined Q_OS_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#pragma comment(lib, "Psapi.lib")
#include <QStyleHints>
#include "console/WindowsConsole.h"
#endif

#include "console/Console.h"
#include "cli/CliController.h"
#include "cli/McpServer.h"
#include "api/AsyncTaskRuntime.h"
#include "api/LauncherApiCore.h"
#include "cli/TuiController.h"

#define STRINGIFY(x) #x
#define TOSTRING(x) STRINGIFY(x)

static const QLatin1String liveCheckFile("live.check");

static void logStartupMemory(const char* phase)
{
#ifdef Q_OS_WIN32
    if (!StartupDiagnostics::enabled())
        return;
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
        qInfo() << "[Startup][Memory]" << phase
                << "private MiB" << (memory.PrivateUsage / (1024 * 1024))
                << "working set MiB" << (memory.WorkingSetSize / (1024 * 1024))
                << "peak working set MiB" << (memory.PeakWorkingSetSize / (1024 * 1024));
    }
#endif
}

PixmapCache* PixmapCache::s_instance = nullptr;

static bool isANSIColorConsole;
[[maybe_unused]] static bool consoleAttached = false;

static QString defaultLogFormat = QStringLiteral(
    "%{time process}"
    " "
    "%{if-debug}Debug:%{endif}"
    "%{if-info}Info:%{endif}"
    "%{if-warning}Warning:%{endif}"
    "%{if-critical}Critical:%{endif}"
    "%{if-fatal}Fatal:%{endif}"
    " "
    "%{if-category}[%{category}] %{endif}"
    "%{message}"
    " "
    "(%{function}:%{line})");

#define ansi_reset "\x1b[0m"
#define ansi_bold "\x1b[1m"
#define ansi_reset_bold "\x1b[22m"
#define ansi_faint "\x1b[2m"
#define ansi_italic "\x1b[3m"
#define ansi_red_fg "\x1b[31m"
#define ansi_green_fg "\x1b[32m"
#define ansi_yellow_fg "\x1b[33m"
#define ansi_blue_fg "\x1b[34m"
#define ansi_purple_fg "\x1b[35m"
#define ansi_inverse "\x1b[7m"

// clang-format off
static QString ansiLogFormat = QStringLiteral(
    ansi_faint "%{time process}" ansi_reset
    " "
    "%{if-debug}" ansi_bold ansi_green_fg "D:" ansi_reset "%{endif}"
    "%{if-info}" ansi_bold ansi_blue_fg "I:" ansi_reset "%{endif}"
    "%{if-warning}" ansi_bold ansi_yellow_fg "W:" ansi_reset_bold "%{endif}"
    "%{if-critical}" ansi_bold ansi_red_fg "C:" ansi_reset_bold "%{endif}"
    "%{if-fatal}" ansi_bold ansi_inverse ansi_red_fg "F:" ansi_reset_bold "%{endif}"
    " "
    "%{if-category}" ansi_bold "[%{category}]" ansi_reset_bold " %{endif}"
    "%{message}"
    " "
    ansi_reset ansi_faint "(%{function}:%{line})" ansi_reset
);
// clang-format on

#undef ansi_inverse
#undef ansi_purple_fg
#undef ansi_blue_fg
#undef ansi_yellow_fg
#undef ansi_green_fg
#undef ansi_red_fg
#undef ansi_italic
#undef ansi_faint
#undef ansi_bold
#undef ansi_reset_bold
#undef ansi_reset

namespace {

/** This is used so that we can output to the log file in addition to the CLI. */
void appDebugOutput(QtMsgType type, const QMessageLogContext& context, const QString& msg)
{
    static std::mutex loggerMutex;
    const std::lock_guard<std::mutex> lock(loggerMutex);  // synchronized, QFile logFile is not thread-safe

    if (isANSIColorConsole) {
        // ensure default is set for log file
        qSetMessagePattern(defaultLogFormat);
    }

    QString out = qFormatLogMessage(type, context, msg);
    if (APPLICATION->logModel) {
        APPLICATION->logModel->append(MessageLevel::fromQtMsgType(type), out);
    }

    out += QChar::LineFeed;
    APPLICATION->logFile->write(out.toUtf8());
    APPLICATION->logFile->flush();

    if (isANSIColorConsole) {
        // format ansi for console;
        qSetMessagePattern(ansiLogFormat);
        out = qFormatLogMessage(type, context, msg);
        out += QChar::LineFeed;
    }

    QTextStream(stderr) << out.toLocal8Bit();
    fflush(stderr);
}

}  // namespace

std::tuple<QDateTime, QString, QString, QString, QString> read_lock_File(const QString& path)
{
    auto contents = QString(FS::read(path));
    auto lines = contents.split('\n');

    QDateTime timestamp;
    QString from, to, target, data_path;
    for (auto line : lines) {
        auto index = line.indexOf("=");
        if (index < 0)
            continue;
        auto left = line.left(index);
        auto right = line.mid(index + 1);
        if (left.toLower() == "timestamp") {
            timestamp = QDateTime::fromString(right, Qt::ISODate);
        } else if (left.toLower() == "from") {
            from = right;
        } else if (left.toLower() == "to") {
            to = right;
        } else if (left.toLower() == "target") {
            target = right;
        } else if (left.toLower() == "data_path") {
            data_path = right;
        }
    }
    return std::make_tuple(timestamp, from, to, target, data_path);
}

namespace {
QString resumedRoot;

QString startupDirectoryOverride()
{
    return qEnvironmentVariable((BuildConfig.LAUNCHER_NAME.toUpper() + "_DATA_DIR").toUtf8().constData());
}

bool resolveStartupDirectory(const QString& rootPath, const QString& dirParam, QString& dataPath,
                             QString& adjustedBy, bool& portable, QString& dataPathError)
{
    QString dataDirEnv;
    if (!dirParam.isEmpty()) {
        // the dir param. it makes multimc data path point to whatever the user specified
        // on command line
        adjustedBy = "Command line";
        dataPath = dirParam;
    } else if (dataDirEnv = startupDirectoryOverride(); !dataDirEnv.isEmpty()) {
        adjustedBy = "System environment";
        dataPath = dataDirEnv;
    } else {
        QDir foo;
        if (DesktopServices::isSnap()) {
            foo = QDir(getenv("SNAP_USER_COMMON"));
        } else {
            foo = QDir(FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), ".."));
        }

        dataPath = foo.absolutePath();
        adjustedBy = "Persistent data path";

        QString configuredDataPath;
        if (!LauncherDataPath::configuredDirectory(rootPath, configuredDataPath, dataPathError)) {
            return false;
        }
        if (!configuredDataPath.isEmpty()) {
            dataPath = configuredDataPath;
            adjustedBy = "Installer data path";
        }

#ifndef Q_OS_MACOS
        // A completed switch to the user data directory leaves UserData in
        // place (removing the process working directory is unsafe on Windows)
        // and disables portable detection until the user switches back.
        const bool forceSystemData = QFile::exists(FS::PathCombine(rootPath, ".luna-use-system-data"));
        if (configuredDataPath.isEmpty() && !forceSystemData) {
            if (auto portableUserData = FS::PathCombine(rootPath, "UserData"); QDir(portableUserData).exists()) {
                dataPath = portableUserData;
                adjustedBy = "Portable user data path";
                portable = true;
            } else if (QFile::exists(FS::PathCombine(rootPath, "portable.txt"))) {
                dataPath = rootPath;
                adjustedBy = "Portable data path";
                portable = true;
            }
        }
#endif
    }
    return true;
}

void reportStartupContext(const QString& root, const QString& id)
{
    const QJsonObject context{ { "dataRoot", root },
                               { "instanceId", id },
                               { "developerBuild", DeveloperMode::isEnabled() },
                               { "developerFullAccess", DeveloperMode::hasFullAccess(root) },
                               { "systemLocale", QLocale::system().uiLanguages().value(0) } };
    std::cout << QJsonDocument(context).toJson(QJsonDocument::Compact).constData() << std::endl;
}

int readStartupResume()
{
    // The single-instance winner writes one byte before JSON-RPC. Read
    // exactly that byte: stdio buffering could swallow the first request.
    char resume = 0;
#ifdef Q_OS_WIN
    DWORD bytes = 0;
    const bool received = ReadFile(GetStdHandle(STD_INPUT_HANDLE), &resume, 1, &bytes, nullptr) && bytes == 1;
#else
    const bool received = ::read(STDIN_FILENO, &resume, 1) == 1;
#endif
    return received ? static_cast<unsigned char>(resume) : -1;
}
} // namespace

#ifdef Q_OS_WIN
// Only handle the exact NeoUI invocation. Keep the normal Qt parser for other modes.
int prepareNeoStartup(int argc, char** argv)
{
    if ((argc != 3 && argc != 5) || QByteArray(argv[argc - 1]) != "--mcp" ||
        QByteArray(argv[argc - 2]) != "--print-startup-context" || (argc == 5 && QByteArray(argv[1]) != "--dir"))
        return -1;

    // Preserve Unicode paths before QApplication and its platform plugin exist.
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args)
        return -1;
    const auto dir = count == 5 ? QString::fromWCharArray(args[2]) : QString();
    LocalFree(args);
    if (count != argc)
        return -1;
    wchar_t module[32768];
    auto length = GetModuleFileNameW(nullptr, module, 32768);
    if (!length || length >= 32768)
        return -1;
    const auto root = QFileInfo(QString::fromWCharArray(module, length)).absolutePath();
    QCoreApplication::setOrganizationName(BuildConfig.LAUNCHER_NAME);
    QCoreApplication::setApplicationName(BuildConfig.LAUNCHER_NAME);
    QString path, source, error;
    bool portable = false;
    const auto cwd = QDir::currentPath();
    if (!resolveStartupDirectory(root, dir, path, source, portable, error) ||
        !FS::ensureFolderPathExists(path) || !QDir::setCurrent(path))
        return -1;
    resumedRoot = QDir::currentPath();
    if (!QDir::setCurrent(cwd))
        return 1;
    reportStartupContext(resumedRoot, ApplicationId::fromPathAndVersion(resumedRoot, BuildConfig.printableVersionString()).toString());
    const int resume = readStartupResume();
    return resume == '+' ? -1 : (resume < 0 ? 0 : 1);
}
#endif

Application::Application(int& argc, char** argv) : QApplication(argc, argv)
{
#if defined Q_OS_WIN32
    // attach the parent console if stdout not already captured
    if (console::AttachWindowsConsole()) {
        consoleAttached = true;
        if (auto err = console::EnableAnsiSupport(); !err) {
            isANSIColorConsole = true;
        } else {
            std::cout << "Error setting up ansi console" << err.message() << std::endl;
        }
    }
#else
    if (console::isConsole()) {
        isANSIColorConsole = true;
    }
#endif

    setOrganizationName(BuildConfig.LAUNCHER_NAME);
    setOrganizationDomain(BuildConfig.LAUNCHER_DOMAIN);
    setApplicationName(BuildConfig.LAUNCHER_NAME);
    setApplicationDisplayName(QString("%1 %2 ClassicUI").arg(BuildConfig.LAUNCHER_DISPLAYNAME, BuildConfig.printableVersionString()));
    setApplicationVersion(BuildConfig.printableVersionString() + "\n" + BuildConfig.GIT_COMMIT);
    setDesktopFileName(BuildConfig.LAUNCHER_APPID);
    m_startTime = QDateTime::currentDateTime();

    // Don't quit on hiding the last window
    this->setQuitOnLastWindowClosed(false);
    this->setQuitLockEnabled(false);

    // Commandline parsing
    QCommandLineParser parser;
    parser.setApplicationDescription(BuildConfig.LAUNCHER_DISPLAYNAME);

    parser.addOptions(
        { { { "d", "dir" }, "Use a custom path as application root (use '.' for current directory)", "directory" },
          { { "l", "launch" }, "Launch the specified instance (by instance ID or UUID)", "instance" },
          { { "s", "server" }, "Join the specified server on launch (only valid in combination with --launch)", "address" },
          { { "w", "world" }, "Join the specified world on launch (only valid in combination with --launch)", "world" },
          { { "a", "profile" }, "Use the account specified by Luna account ID or unique profile name (only valid with --launch)", "profile" },
          { { "o", "offline" }, "Launch offline, with given player name (only valid in combination with --launch)", "offline" },
          { "alive", "Write a small '" + liveCheckFile + "' file after the launcher starts" },
          { "show-window", "Show the main launcher window (useful in combination with --launch)" },
          { { "I", "import" }, "Import instance or resource from specified local path or URL", "url" },
          { "show", "Opens the window for the specified instance (by instance ID)", "show" },
          { "cli", "Run one command without displaying the GUI" },
          { "print-startup-context", "Print resolved data directory and single-instance ID and exit (--cli), or wait for NeoUI to resume (--mcp)" },
          { "mcp", "Run an MCP server over standard input/output" },
          { "tui", "Run the interactive terminal interface" },
          { "json", "Print CLI results as JSON" },
          { "non-interactive", "Fail instead of prompting for missing CLI input" },
          { "password-stdin", "Read one account password from standard input" },
          { "wait", "Wait for the launched game to exit" },
          { "detach", "Detach after the game process starts (the default)" },
          { "reveal-secrets", "Include sensitive values in headless settings output" },
          { "yes", "Confirm a destructive headless operation" },
          { "permanent", "Permanently delete an instance instead of moving it to the trash" },
          { "force", "Allow a destructive operation despite linked instances" },
          { "name", "Override the imported instance name", "name" },
          { "username", "Account username", "username" },
          { "auth-url", "Yggdrasil authentication server URL", "url" },
          { "session-url", "Yggdrasil session server URL", "url" },
          { "source-name", "Yggdrasil service display name", "name" },
          { "server-id", "UnifiedPass server ID", "id" },
          { "profile-id", "Select a specific third-party game profile", "id" },
          { "minecraft-profile-name", "Create a missing Microsoft Java profile with this name", "name" } });

    // Has to be positional for some OS to handle that properly
    parser.addPositionalArgument("URL", "Import the resource(s) at the given URL(s) (same as -I / --import)", "[URL...]");

    parser.addHelpOption();
    parser.addVersionOption();

    parser.process(arguments());

    m_cliOptions.cli = parser.isSet("cli");
    m_cliOptions.mcp = parser.isSet("mcp");
    m_cliOptions.tui = parser.isSet("tui");
    m_cliOptions.json = parser.isSet("json");
    m_cliOptions.nonInteractive = parser.isSet("non-interactive");
    m_cliOptions.passwordStdin = parser.isSet("password-stdin");
    m_cliOptions.wait = parser.isSet("wait");
    m_cliOptions.detach = parser.isSet("detach");
    m_cliOptions.revealSecrets = parser.isSet("reveal-secrets");
    m_cliOptions.yes = parser.isSet("yes");
    m_cliOptions.permanent = parser.isSet("permanent");
    m_cliOptions.force = parser.isSet("force");
    m_cliOptions.command = parser.positionalArguments();
    m_cliOptions.name = parser.value("name");
    m_cliOptions.profile = parser.value("profile");
    m_cliOptions.offlineName = parser.value("offline");
    m_cliOptions.server = parser.value("server");
    m_cliOptions.world = parser.value("world");
    m_cliOptions.username = parser.value("username");
    m_cliOptions.authUrl = parser.value("auth-url");
    m_cliOptions.sessionUrl = parser.value("session-url");
    m_cliOptions.sourceName = parser.value("source-name");
    m_cliOptions.serverId = parser.value("server-id");
    m_cliOptions.profileId = parser.value("profile-id");
    m_cliOptions.minecraftProfileName = parser.value("minecraft-profile-name");
    const int headlessModes = static_cast<int>(m_cliOptions.cli) + static_cast<int>(m_cliOptions.mcp) + static_cast<int>(m_cliOptions.tui);
    if (headlessModes > 1) {
        std::cerr << "--cli, --mcp and --tui are mutually exclusive\n";
        m_status = Application::Failed;
        return;
    }
    if (parser.isSet("print-startup-context") && !m_cliOptions.cli && !m_cliOptions.mcp) {
        std::cerr << "--print-startup-context requires --cli or --mcp\n";
        m_status = Application::Failed;
        return;
    }

    m_instanceIdToLaunch = parser.value("launch");
    m_serverToJoin = parser.value("server");
    m_worldToJoin = parser.value("world");
    m_profileToUse = parser.value("profile");
    if (parser.isSet("offline")) {
        m_launchOffline = true;
        m_offlineName = parser.value("offline");
    }
    m_liveCheck = parser.isSet("alive");

    m_instanceIdToShowWindowOf = parser.value("show");
    m_showMainWindow = parser.isSet("show-window");

    if (!m_cliOptions.isHeadless()) {
        for (auto url : parser.values("import")) {
            m_urlsToImport.append(normalizeImportUrl(url));
        }

        // treat unspecified positional arguments as import urls
        for (auto url : parser.positionalArguments()) {
            m_urlsToImport.append(normalizeImportUrl(url));
        }
    }

    // error if --launch is missing with --server or --profile
    if (!m_cliOptions.isHeadless() &&
        (!m_serverToJoin.isEmpty() || !m_worldToJoin.isEmpty() || !m_profileToUse.isEmpty() || m_launchOffline) &&
        m_instanceIdToLaunch.isEmpty()) {
        std::cerr << "--server, --profile and --offline can only be used in combination with --launch!" << std::endl;
        m_status = Application::Failed;
        return;
    }

    QString origcwdPath = QDir::currentPath();
    QString binPath = applicationDirPath();

    {
        // Root path is used for updates and portable data
#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)
        QDir foo(FS::PathCombine(binPath, ".."));  // typically portable-root or /usr
        m_rootPath = foo.absolutePath();
#elif defined(Q_OS_WIN32)
        m_rootPath = binPath;
#elif defined(Q_OS_MAC)
        QDir foo(FS::PathCombine(binPath, "../.."));
        m_rootPath = foo.absolutePath();
        // on macOS, touch the root to force Finder to reload the .app metadata (and fix any icon change issues)
        FS::updateTimestamp(m_rootPath);
#endif
    }

    QString adjustedBy, dataPath, dataPathError;
    auto requestedDirectory = parser.value("dir");
#ifdef Q_OS_ANDROID
    if (requestedDirectory.isEmpty() && qEnvironmentVariableIsSet("LUNA_ANDROID_FILES"))
        requestedDirectory = QDir(qEnvironmentVariable("LUNA_ANDROID_FILES")).filePath("luna");
#endif
    if (!resolveStartupDirectory(m_rootPath, requestedDirectory, dataPath, adjustedBy, m_portable, dataPathError)) {
        showFatalErrorMessage("Invalid launcher data directory.", dataPathError);
        return;
    }

    if (!FS::ensureFolderPathExists(dataPath)) {
        showFatalErrorMessage(
            "The launcher data folder could not be created.",
            QString("The launcher data folder could not be created.\n"
                    "\n"
                    "Make sure you have the right permissions to the launcher data folder and any folder needed to access it.\n"
                    "(%1)\n"
                    "\n"
                    "The launcher cannot continue until you fix this problem.")
                .arg(dataPath));
        return;
    }
    if (!QDir::setCurrent(dataPath)) {
        showFatalErrorMessage("The launcher data folder could not be opened.",
                              QString("The launcher data folder could not be opened.\n"
                                      "\n"
                                      "Make sure you have the right permissions to the launcher data folder.\n"
                                      "(%1)\n"
                                      "\n"
                                      "The launcher cannot continue until you fix this problem.")
                                  .arg(dataPath));
        return;
    }
    // Keep the resolved absolute path.  NeoUI may complete migration after
    // startup, and relative paths would otherwise be resolved against the
    // already changed working directory a second time.
    m_dataPath = QDir::currentPath();

    /*
     * Establish the mechanism for communication with an already running PrismLauncher that uses the same data path.
     * If there is one, tell it what the user actually wanted to do and exit.
     * We want to initialize this before logging to avoid messing with the log of a potential already running copy.
     */
    auto appID = ApplicationId::fromPathAndVersion(QDir::currentPath(), BuildConfig.printableVersionString());
    if (!resumedRoot.isEmpty()) {
        // Never acquire a different directory after the host arbitrated.
        if (resumedRoot != m_dataPath || !m_cliOptions.mcp) {
            std::cerr << "Startup data directory changed during arbitration." << std::endl;
            m_status = Application::Failed;
            return;
        }
    } else if (parser.isSet("print-startup-context")) {
        // Native and Web UIs must agree on portable/environment/--dir resolution.
        // This query is safe while another backend owns the directory: it returns
        // before acquiring LocalPeer or opening logs, settings and accounts.
        reportStartupContext(m_dataPath, appID.toString());
        if (!m_cliOptions.mcp) {
            m_status = Application::Succeeded;
            return;
        }
        const int resume = readStartupResume();
        if (resume != '+') {
            m_status = resume < 0 ? Application::Succeeded : Application::Failed;
            return;
        }
    }
#ifndef Q_OS_ANDROID
    {
        // FIXME: you can run the same binaries with multiple data dirs and they won't clash. This could cause issues for updates.
        m_peerInstance = new LocalPeer(this, appID);
        connect(m_peerInstance, &LocalPeer::messageReceived, this, &Application::messageReceived);
        if (m_peerInstance->isClient()) {
            if (m_cliOptions.mcp && McpServer::attachToClassic(appID.toString(), this)) {
                m_status = Application::Initialized;
                return;
            }
            if (m_cliOptions.isHeadless()) {
                std::cerr << "The launcher data directory is already in use by another process.\n";
                m_status = Application::Failed;
                return;
            }
            bool sentMessage = false;
            int timeout = 2000;

            if (m_instanceIdToLaunch.isEmpty()) {
                ApplicationMessage activate;
                activate.command = "activate";
                sentMessage = m_peerInstance->sendMessage(activate.serialize(), timeout);

                if (!m_urlsToImport.isEmpty()) {
                    for (auto url : m_urlsToImport) {
                        ApplicationMessage import;
                        import.command = "import";
                        import.args.insert("url", url.toString());
                        sentMessage = m_peerInstance->sendMessage(import.serialize(), timeout);
                    }
                }
            } else {
                ApplicationMessage launch;
                launch.command = "launch";
                launch.args["id"] = m_instanceIdToLaunch;

                if (!m_serverToJoin.isEmpty()) {
                    launch.args["server"] = m_serverToJoin;
                } else if (!m_worldToJoin.isEmpty()) {
                    launch.args["world"] = m_worldToJoin;
                }
                if (!m_profileToUse.isEmpty()) {
                    launch.args["profile"] = m_profileToUse;
                }
                if (m_launchOffline) {
                    launch.args["offline_enabled"] = "true";
                    launch.args["offline_name"] = m_offlineName;
                }
                sentMessage = m_peerInstance->sendMessage(launch.serialize(), timeout);
            }
            if (sentMessage) {
                m_status = Application::Succeeded;
                return;
            } else {
                std::cerr << "Unable to redirect command to already running instance\n";
                // C function not Qt function - event loop not started yet
                ::exit(1);
            }
        }
    }
#endif

    // init the logger
    {
        static const QString baseLogFile = BuildConfig.LAUNCHER_NAME + "-%0.log";
        static const QString logBase = FS::PathCombine("logs", baseLogFile);
        if (FS::ensureFolderPathExists("logs")) {  // if this did not fail
            for (auto i = 0; i <= 4; i++)
                if (auto oldName = baseLogFile.arg(i);
                    QFile::exists(oldName))  // do not pointlessly delete new files if the old ones are not there
                    FS::move(oldName, logBase.arg(i));
        }

        for (auto i = 4; i > 0; i--)
            FS::move(logBase.arg(i - 1), logBase.arg(i));

        logFile = std::unique_ptr<QFile>(new QFile(logBase.arg(0)));
        if (!logFile->open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
            showFatalErrorMessage("The launcher data folder is not writable!",
                                  QString("The launcher couldn't create a log file - %1.\n"
                                          "\n"
                                          "Make sure you have write permissions to the data folder.\n"
                                          "(%2)\n"
                                          "\n"
                                          "The launcher cannot continue until you fix this problem.")
                                      .arg(logFile->errorString())
                                      .arg(dataPath));
            return;
        }
        qInstallMessageHandler(appDebugOutput);
        qSetMessagePattern(defaultLogFormat);

        logModel.reset(new LogModel(this));

        bool foundLoggingRules = false;

        auto logRulesFile = QStringLiteral("qtlogging.ini");
        auto logRulesPath = FS::PathCombine(dataPath, logRulesFile);

        qInfo() << "Testing" << logRulesPath << "...";
        foundLoggingRules = QFile::exists(logRulesPath);

        // search the dataPath()
        // seach app data standard path
        if (!foundLoggingRules && !isPortable() && parser.value("dir").isEmpty() && startupDirectoryOverride().isEmpty()) {
            logRulesPath = QStandardPaths::locate(QStandardPaths::AppDataLocation, FS::PathCombine("..", logRulesFile));
            if (!logRulesPath.isEmpty()) {
                qInfo() << "Found" << logRulesPath << "...";
                foundLoggingRules = true;
            }
        }
        // seach root path
        if (!foundLoggingRules) {
#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)
            logRulesPath = FS::PathCombine(m_rootPath, "share", BuildConfig.LAUNCHER_NAME, logRulesFile);
#else
            logRulesPath = FS::PathCombine(m_rootPath, logRulesFile);
#endif
            qInfo() << "Testing" << logRulesPath << "...";
            foundLoggingRules = QFile::exists(logRulesPath);
        }

        if (foundLoggingRules) {
            // load and set logging rules
            qInfo() << "Loading logging rules from:" << logRulesPath;
            QSettings loggingRules(logRulesPath, QSettings::IniFormat);
            loggingRules.beginGroup("Rules");
            QStringList rule_names = loggingRules.childKeys();
            QStringList rules;
            qInfo() << "Setting log rules:";
            for (auto rule_name : rule_names) {
                auto rule = QString("%1=%2").arg(rule_name).arg(loggingRules.value(rule_name).toString());
                rules.append(rule);
                qInfo() << "    " << rule;
            }
            auto rules_str = rules.join("\n");
            if (StartupDiagnostics::enabled()) {
                rules.append("qt.qpa.fonts.debug=true");
                rules.append("qt.gui.fonts.debug=true");
                rules_str = rules.join("\n");
                qInfo() << "[Startup][Diagnostics] Qt font logging enabled";
            }
            QLoggingCategory::setFilterRules(rules_str);
        }
        if (!foundLoggingRules && StartupDiagnostics::enabled()) {
            QLoggingCategory::setFilterRules(QStringLiteral("qt.qpa.fonts.debug=true\nqt.gui.fonts.debug=true"));
            qInfo() << "[Startup][Diagnostics] Qt font logging enabled";
        }

        qInfo() << "<> Log initialized.";
    }

    {
        // A headless sidecar has no QWidget to show the classic migration
        // prompt. Record the same candidates and let NeoUI ask the user before
        // copying anything. The classic UI keeps its existing startup flow.
        if (isHeadless()) {
            const auto addCandidate = [this](const QString& oldData, const QString& name, const QString& configFile) {
                const QString nomigratePath = FS::PathCombine(m_dataPath, name + "_nomigrate.txt");
                const QStringList configPaths = { FS::PathCombine(oldData, configFile), FS::PathCombine(oldData, BuildConfig.LAUNCHER_CONFIGFILE) };
                bool configExists = false;
                for (const auto& path : configPaths) configExists |= QFileInfo::exists(path);
                if (!configExists || QFileInfo::exists(nomigratePath)) return;
                m_pendingDataMigrations.append({ name, oldData, configFile });
            };
            addCandidate(FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../PrismLauncher"),
                         "PrismLauncher", "prismlauncher.cfg");
            addCandidate(FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../PolyMC"), "PolyMC", "polymc.cfg");
            addCandidate(FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../multimc"), "MultiMC", "multimc.cfg");
        } else {
            bool migrated = false;
            if (!migrated)
                migrated = handleDataMigration(
                    m_dataPath, FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../PrismLauncher"),
                    "PrismLauncher", "prismlauncher.cfg");
            if (!migrated)
                migrated = handleDataMigration(
                    m_dataPath, FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../PolyMC"), "PolyMC",
                    "polymc.cfg");
            if (!migrated)
                migrated = handleDataMigration(
                    m_dataPath, FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../multimc"), "MultiMC",
                    "multimc.cfg");
            // Leave before settings bootstrap creates a config that prevents retry.
            if (m_status != Application::StartingUp)
                return;
        }
    }

    {
        qInfo() << qPrintable(BuildConfig.LAUNCHER_DISPLAYNAME + ", " + QString(BuildConfig.LAUNCHER_COPYRIGHT).replace("\n", ", "));
        qInfo() << "Version                    : " << BuildConfig.printableVersionString();
        qInfo() << "Platform                   : " << BuildConfig.BUILD_PLATFORM;
        qInfo() << "Git commit                 : " << BuildConfig.GIT_COMMIT;
        qInfo() << "Git refspec                : " << BuildConfig.GIT_REFSPEC;
        qInfo() << "Compiled for               : " << BuildConfig.systemID();
        qInfo() << "Compiled by                : " << BuildConfig.compilerID();
        qInfo() << "Build Artifact             : " << BuildConfig.BUILD_ARTIFACT;
        qInfo() << "Updates Enabled           : " << (updaterEnabled() ? "Yes" : "No");

        if (adjustedBy.size()) {
            qInfo() << "Work dir before adjustment : " << origcwdPath;
            qInfo() << "Work dir after adjustment  : " << QDir::currentPath();
            qInfo() << "Adjusted by                : " << adjustedBy;
        } else {
            qInfo() << "Work dir                   : " << QDir::currentPath();
        }
        qInfo() << "Binary path                : " << binPath;
        qInfo() << "Application root path      : " << m_rootPath;
        if (!m_instanceIdToLaunch.isEmpty()) {
            qInfo() << "ID of instance to launch   : " << m_instanceIdToLaunch;
        }
        if (!m_serverToJoin.isEmpty()) {
            qInfo() << "Address of server to join  :" << m_serverToJoin;
        } else if (!m_worldToJoin.isEmpty()) {
            qInfo() << "Name of the world to join  :" << m_worldToJoin;
        }
        qInfo() << "<> Paths set.";
    }

    if (m_liveCheck) {
        QFile check(liveCheckFile);
        if (check.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            auto payload = appID.toString().toUtf8();
            if (check.write(payload) == payload.size()) {
                check.close();
            } else {
                qWarning() << "Could not write into" << liveCheckFile << "error:" << check.errorString();
                check.remove();  // also closes file!
            }
        } else {
            qWarning() << "Could not open" << liveCheckFile << "for writing:" << check.errorString();
        }
    }

    // A fresh headless backend must leave the config absent until the first
    // explicit change. Bootstrap defaults otherwise create a config before
    // NeoUI can ask about migration, making every candidate look unsafe.
    const bool deferInitialSettingsSave = isHeadless() && !QFileInfo::exists(FS::PathCombine(m_dataPath, BuildConfig.LAUNCHER_CONFIGFILE));

    // Initialize application settings
    {
        // Provide a fallback for migration from PolyMC
        m_settings.reset(new INISettingsObject({ BuildConfig.LAUNCHER_CONFIGFILE, "polymc.cfg", "multimc.cfg" }, this));
        if (deferInitialSettingsSave)
            m_settings->suspendSave();

        // Theming
        m_settings->registerSetting("IconTheme", QString());
        m_settings->registerSetting("ApplicationTheme", QString());
        m_settings->registerSetting("BackgroundCat", QString("kitteh"));
        m_settings->registerSetting("ThemeDownloadSources", QStringList{ "https://github.com/PrismLauncher/Themes" });
        m_settings->registerSetting("ThemeDownloadSource", QString("https://github.com/PrismLauncher/Themes"));

        // Remembered state
        m_settings->registerSetting("LastUsedGroupForNewInstance", QString());

        m_settings->registerSetting("MenuBarInsteadOfToolBar", false);
        m_settings->registerSetting("UseNewUI", false);
        m_settings->registerSetting("InstanceToolbarFixedWidth", false);
        // Alternate UIs persist their first-run wizard completion in the
        // launcher settings so switching between Classic UI and NeoUI does not
        // restart the wizard or depend on WebView localStorage.
        m_settings->registerSetting("NeoUISetupComplete", false);

        // Multiplayer features visibility
        m_settings->registerSetting("ShowServerPreview", true);
        m_settings->registerSetting("ServerPreviewDynamicWidth", true);
        m_settings->registerSetting("ShowTerracottaToolBar", true);
        m_settings->registerSetting("ShowYukariConnectToolBar", true);
        m_settings->registerSetting("ShowTerracottaStatusBar", true);
        m_settings->registerSetting("ShowYukariConnectStatusBar", true);
        m_settings->registerSetting("TerracottaStartupMode", 1);

        m_settings->registerSetting("NumberOfConcurrentTasks", 10);
        m_settings->registerSetting("KeepImportedClientFilename", true);
        auto fileLimit = m_settings->registerSetting("FileOperationThreadLimit", 0);
        const auto configureFilePool = [](int limit) {
            fileOperationPool().setMaxThreadCount(limit > 0 ? limit : qMax(1, QThread::idealThreadCount()));
        };
        configureFilePool(fileLimit->get().toInt());
        connect(fileLimit.get(), &Setting::SettingChanged, this, [configureFilePool](const Setting&, QVariant value) {
            configureFilePool(value.toInt());
        });
        connect(fileLimit.get(), &Setting::settingReset, this, [configureFilePool] { configureFilePool(0); });
        m_settings->registerSetting("NumberOfConcurrentDownloads", 6);
        m_settings->registerSetting("NetworkRetryLimit", 2);
        m_settings->registerSetting("NumberOfManualRetries", 1);
        m_settings->registerSetting("RequestTimeout", 60);
        m_settings->registerSetting("Aria2Enabled", false);
        m_settings->registerSetting("Aria2ExecutablePath", "");
        m_settings->registerSetting("Aria2AutoInstall", true);
        m_settings->registerSetting("Aria2FallbackToQt", true);
        m_settings->registerSetting("Aria2FollowLauncherDownloadLimits", true);
        m_settings->registerSetting("Aria2MaxConcurrentDownloads", 6);
        m_settings->registerSetting("Aria2MaxConnectionPerServer", 8);
        m_settings->registerSetting("Aria2Split", 8);
        m_settings->registerSetting("Aria2MinSplitSize", "1M");
        m_settings->registerSetting("Aria2FileAllocation", "none");
        m_settings->registerSetting("Aria2Continue", true);
        m_settings->registerSetting("Aria2RpcPort", 0);
        m_settings->registerSetting("Aria2PollInterval", 500);
        m_settings->registerSetting("Aria2ExtraArgs", "");
        m_settings->registerSetting("Aria2UseLauncherProxy", true);
        m_settings->registerSetting("Aria2ProxyType", "None");
        m_settings->registerSetting("Aria2ProxyAddr", "127.0.0.1");
        m_settings->registerSetting("Aria2ProxyPort", 8080);
        m_settings->registerSetting("Aria2ProxyUser", "");
        m_settings->registerSetting("Aria2ProxyPass", "");

        // Download backend: 0=Qt, 1=Aria2, 2=dotNetDownload (default)
        m_settings->registerSetting("DownloadDiagnostics", false);
        m_settings->registerSetting("ShowDownloadEngine", false);
        m_settings->registerSetting("OverwriteForgeUid", false);
        m_settings->registerSetting("DownloadBackend", 2);
        m_settings->registerSetting({ "LunaDownloadFallbackToQt", "PclDownloadFallbackToQt" }, false);
        m_settings->registerSetting({ "LunaDownloadThreadLimit", "PclDownloadThreadLimit" }, 8);
        m_settings->registerSetting({ "LunaDownloadChunkLimit", "PclDownloadChunkLimit" }, 4);
        m_settings->registerSetting("CacheDownloadArtifacts", false);
        m_settings->registerSetting({ "LunaDownloadSmartConcurrency", "PclDownloadSmartConcurrency" }, false);
        m_settings->registerSetting({ "LunaDownloadSkipRangeProbe", "PclDownloadSkipRangeProbe" }, false);
        m_settings->registerSetting("SharedResourceLibrary", false);
        m_settings->registerSetting({ "LunaDownloadSingleSmallFiles", "PclDownloadSingleSmallFiles" }, false);
        m_settings->registerSetting({ "LunaDownloadSlowTakeover", "PclDownloadSlowTakeover" }, true);
        m_settings->registerSetting({ "LunaDownloadSlowKiB", "PclDownloadSlowKiB" }, 16);
        m_settings->registerSetting("LibraryDownloadPatchesEnabled", false);
        m_settings->registerSetting({ "LunaDownloadSpeedLimitKBps", "PclDownloadSpeedLimitKBps" }, 0);
        QString defaultMonospace;
        int defaultSize = 11;
#ifdef Q_OS_WIN32
        defaultMonospace = "Courier";
        defaultSize = 10;
#elif defined(Q_OS_MAC)
        defaultMonospace = "Menlo";
#else
        defaultMonospace = "Monospace";
#endif

        // A Windows MCP host has no console widget at startup. Use the
        // Windows monospace family directly and leave fallback to Qt when
        // a Classic console is actually created. Saved fonts still win.
#ifdef Q_OS_WIN
        if (m_cliOptions.mcp) {
            m_settings->registerSetting("ConsoleFont", QStringLiteral("Courier New"));
        } else
#endif
        {
            QFont consoleFont;
            consoleFont.setFamily(defaultMonospace);
            consoleFont.setStyleHint(QFont::Monospace);
            consoleFont.setFixedPitch(true);
            QElapsedTimer fontResolveTimer;
            fontResolveTimer.start();
            QFontInfo consoleFontInfo(consoleFont);
            QString resolvedDefaultMonospace = consoleFontInfo.family();
            if (StartupDiagnostics::enabled()) {
                qInfo() << "[Startup][Fonts] Console font resolution ms" << fontResolveTimer.elapsed();
            }
            QFont resolvedFont(resolvedDefaultMonospace);
            qDebug() << "Detected default console font:" << resolvedDefaultMonospace
                     << ", substitutions:" << resolvedFont.substitutions().join(',');

            m_settings->registerSetting("ConsoleFont", resolvedDefaultMonospace);
        }
        m_settings->registerSetting("ConsoleFontSize", defaultSize);
        m_settings->registerSetting("ConsoleMaxLines", 100000);
        m_settings->registerSetting("ConsoleOverflowStop", true);
        m_settings->registerSetting("ConsoleColorScheme", QString("Builtin Dark"));

        logModel->setMaxLines(getConsoleMaxLines(settings()));
        logModel->setStopOnOverflow(shouldStopOnConsoleOverflow(settings()));
        logModel->setOverflowMessage(tr("Cannot display this log since the log length surpassed %1 lines.").arg(logModel->getMaxLines()));

        // Folders
        m_settings->registerSetting("InstanceDir", "instances");
        m_settings->registerSetting("TemplateDir", "instance-template");
        m_settings->registerSetting("DownloadGameFilesDuringInstanceCreation", true);
        m_settings->registerSetting("EnableCat", true);
        m_settings->registerSetting("EditInstanceOnDoubleClick", false);
        m_settings->registerSetting("WorldTools", "{}");
        m_settings->registerSetting({ "CentralModsDir", "ModsDir" }, "mods");
        m_settings->registerSetting("IconsDir", "icons");
        m_settings->registerSetting("DownloadsDir", QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
        m_settings->registerSetting("DownloadsDirWatchRecursive", false);
        m_settings->registerSetting("MoveModsFromDownloadsDir", false);
        m_settings->registerSetting("CurseForgeDownloadBrowser", "Embedded");
        m_settings->registerSetting("CurseForgeExternalToolEnabled", false);
        m_settings->registerSetting("CurseForgeExternalToolPath", "");
        m_settings->registerSetting("SkinsDir", "skins");
        m_settings->registerSetting("JavaDir", "java");

#ifdef Q_OS_MACOS
        // Folder security-scoped bookmarks
        m_settings->registerSetting("InstanceDirBookmark", "");
        m_settings->registerSetting("CentralModsDirBookmark", "");
        m_settings->registerSetting("IconsDirBookmark", "");
        m_settings->registerSetting("DownloadsDirBookmark", "");
        m_settings->registerSetting("SkinsDirBookmark", "");
        m_settings->registerSetting("JavaDirBookmark", "");
        m_settings->registerSetting("TemplateDirBookmark", "");
#endif

        // Editors
        m_settings->registerSetting("JsonEditor", QString());

        // Language
        m_settings->registerSetting("Language", QString());
        m_settings->registerSetting("UseSystemLocale", false);

        // Console
        m_settings->registerSetting("ShowConsole", false);
        m_settings->registerSetting("AutoCloseConsole", false);
        m_settings->registerSetting("ShowConsoleOnError", true);
        m_settings->registerSetting("LogPrePostOutput", true);

        // Window Size
        m_settings->registerSetting({ "LaunchMaximized", "MCWindowMaximize" }, false);
        m_settings->registerSetting({ "MinecraftWinWidth", "MCWindowWidth" }, 854);
        m_settings->registerSetting({ "MinecraftWinHeight", "MCWindowHeight" }, 480);

        // Proxy Settings
        m_settings->registerSetting("ProxyType", "None");
        m_settings->registerSetting({ "ProxyAddr", "ProxyHostName" }, "127.0.0.1");
        m_settings->registerSetting("ProxyPort", 8080);
        m_settings->registerSetting({ "ProxyUser", "ProxyUsername" }, "");
        m_settings->registerSetting({ "ProxyPass", "ProxyPassword" }, "");

        // Memory
        m_settings->registerSetting({ "MinMemAlloc", "MinMemoryAlloc" }, 512);
        m_settings->registerSetting({ "MaxMemAlloc", "MaxMemoryAlloc" }, SysInfo::defaultMaxJvmMem());
        m_settings->registerSetting("PermGen", 128);
        m_settings->registerSetting("LowMemWarning", true);

        // Java Settings
        m_settings->registerSetting("JavaPath", "");
        m_settings->registerSetting("CustomJavaPaths", "");
        m_settings->registerSetting("PinnedJavaPaths", "{}");
        m_settings->registerSetting("JavaSignature", "");
        m_settings->registerSetting("JavaArchitecture", "");
        m_settings->registerSetting("JavaRealArchitecture", "");
        m_settings->registerSetting("JavaVersion", "");
        m_settings->registerSetting("JavaVendor", "");
        m_settings->registerSetting("LastHostname", "");
        m_settings->registerSetting("JvmArgs", "");
        m_settings->registerSetting("IgnoreJavaCompatibility", false);
        m_settings->registerSetting("IgnoreJavaWizard", false);
        auto defaultEnableAutoJava = m_settings->get("JavaPath").toString().isEmpty();
        m_settings->registerSetting("AutomaticJavaSwitch", true);
        m_settings->registerSetting("AutomaticJavaDownload", defaultEnableAutoJava);
        m_settings->registerSetting("UserAskedAboutAutomaticJavaDownload", false);

        // Legacy settings
        m_settings->registerSetting("OnlineFixes", false);

        // Native library workarounds
        m_settings->registerSetting("UseNativeOpenAL", false);
        m_settings->registerSetting("UseNativeSDL", false);
        m_settings->registerSetting("CustomOpenALPath", "");
        m_settings->registerSetting("CustomSDLPath", "");
        m_settings->registerSetting("UseNativeGLFW", false);
        m_settings->registerSetting("CustomGLFWPath", "");

        // Performance related options
        m_settings->registerSetting("EnableFeralGamemode", false);
        m_settings->registerSetting("EnableMangoHud", false);
        m_settings->registerSetting("UseDiscreteGpu", false);
#ifdef Q_OS_WIN
        m_settings->registerSetting("RecommendDiscreteGpu", true);
#endif
        m_settings->registerSetting("UseZink", false);

        // Game time
        m_settings->registerSetting("ShowGameTime", true);
        m_settings->registerSetting("ShowGlobalGameTime", true);
        m_settings->registerSetting("RecordGameTime", true);
        m_settings->registerSetting("ShowGameTimeWithoutDays", false);

        // Minecraft mods
        m_settings->registerSetting("ModMetadataDisabled", false);
        m_settings->registerSetting("ModUpdateReleaseTypes", "[]");
        m_settings->registerSetting("ModDependenciesDisabled", false);
        m_settings->registerSetting("McModSearchEnabled", true);
        m_settings->registerSetting("SkipModpackUpdatePrompt", false);
        m_settings->registerSetting("ShowModIncompat", false);

        // Minecraft offline player name
        m_settings->registerSetting("LastOfflinePlayerName", "");

        // Wrapper command for launch
        m_settings->registerSetting("WrapperCommand", "");

        // Custom Commands
        m_settings->registerSetting({ "PreLoadCommand", "PreLoadCmd" }, "");
        m_settings->registerSetting({ "PreLaunchCommand", "PreLaunchCmd" }, "");
        m_settings->registerSetting({ "PostExitCommand", "PostExitCmd" }, "");

        // The cat
        m_settings->registerSetting("TheCat", false);
        m_settings->registerSetting("CatOpacity", 100);
        m_settings->registerSetting("CatFit", "fit");

        m_settings->registerSetting("StatusBarVisible", true);
        m_settings->registerSetting("ShowNewsBar", true);

        m_settings->registerSetting("ToolbarsLocked", false);

        // Instance
        m_settings->registerSetting("InstSortMode", "Name");
        m_settings->registerSetting("InstRenamingMode", "AskEverytime");
        m_settings->registerSetting("SelectedInstance", QString());

        // Window state and geometry
        m_settings->registerSetting("MainWindowState", "");
        m_settings->registerSetting("MainWindowGeometry", "");

        m_settings->registerSetting("ConsoleWindowState", "");
        m_settings->registerSetting("ConsoleWindowGeometry", "");

        m_settings->registerSetting("SettingsGeometry", "");

        m_settings->registerSetting("PagedGeometry", "");

        m_settings->registerSetting("NewInstanceGeometry", "");

        m_settings->registerSetting("UpdateDialogGeometry", "");

        m_settings->registerSetting("NewsGeometry", "");

        m_settings->registerSetting("ModDownloadGeometry", "");
        m_settings->registerSetting("RPDownloadGeometry", "");
        m_settings->registerSetting("TPDownloadGeometry", "");
        m_settings->registerSetting("ShaderDownloadGeometry", "");
        m_settings->registerSetting("DataPackDownloadGeometry", "");

        // data pack window
        // in future, more pages may be added - so this name is chosen to avoid needing migration
        m_settings->registerSetting("WorldManagementGeometry", "");

        // HACK: This code feels so stupid is there a less stupid way of doing this?
        {
            m_settings->registerSetting("PastebinURL", "");
            m_settings->registerSetting("PastebinType", PasteUpload::Type(PasteUpload::Type::Mclogs).toInt());
            m_settings->registerSetting("PastebinCustomAPIBase", "");

            QString pastebinURL = m_settings->get("PastebinURL").toString();

            bool userHadDefaultPastebin = pastebinURL == "https://0x0.st";
            if (!pastebinURL.isEmpty() && !userHadDefaultPastebin) {
                m_settings->set("PastebinType", PasteUpload::Type(PasteUpload::Type::NullPointer).toInt());
                m_settings->set("PastebinCustomAPIBase", pastebinURL);
                m_settings->reset("PastebinURL");
            }

            bool ok;
            int pasteType = m_settings->get("PastebinType").toInt(&ok);
            // If PastebinType is invalid then reset the related settings.
            if (!ok || !PasteUpload::Type(pasteType).isValid()) {
                m_settings->reset("PastebinType");
                m_settings->reset("PastebinCustomAPIBase");
            }
        }
        {
            // Meta URL
        m_settings->registerSetting("MetaURLOverride", "");
#ifdef Q_OS_ANDROID
        // Keep the optional resource proxy out of cold metadata loads. Authentication
        // and its account cache can still start the local service independently.
        m_settings->registerSetting("LocalServiceCache", false);
#else
        m_settings->registerSetting("LocalServiceCache", true);
#endif
        m_settings->registerSetting("YggdrasilAccountCache", true);
        m_settings->registerSetting("LocalYggdrasilExternal", false);
        m_settings->registerSetting("LocalYggdrasilPort", 25585);
        m_settings->registerSetting("LocalYggdrasilPublicUrl", "");

            QUrl metaUrl(m_settings->get("MetaURLOverride").toString());

            // get rid of invalid meta urls
            if (!metaUrl.isEmpty() && (!metaUrl.isValid() || (metaUrl.scheme() != "http" && metaUrl.scheme() != "https")))
                m_settings->reset("MetaURLOverride");

            // Resource URL
            m_settings->registerSetting({ "ResourceURLOverride", "ResourceURL" }, "");

            QUrl resourceUrl(m_settings->get("ResourceURLOverride").toString());

            // get rid of invalid resource urls
            if (!resourceUrl.isEmpty() && (!resourceUrl.isValid() || (resourceUrl.scheme() != "http" && resourceUrl.scheme() != "https")))
                m_settings->reset("ResourceURLOverride");
        }
        {
            // Download Mirror Settings
            m_settings->registerSetting("DownloadMirrorType", MirrorDownload::MirrorType::Official);
            m_settings->registerSetting("ModrinthMirror", ModApiMirror::Official);
            m_settings->registerSetting("CurseForgeMirror", ModApiMirror::Official);
            m_settings->registerSetting("ModrinthMirrorURL", "");
            m_settings->registerSetting("CurseForgeMirrorURL", "");
            // Optional replacement base for cdn.modrinth.com file downloads
            // (used by the blocked-mod Modrinth fallback). Empty = official CDN.
            m_settings->registerSetting("ModrinthDownloadMirrorURL", "");
            m_settings->registerSetting("LibrariesURL", "");
            m_settings->registerSetting({ "LegacyFMLLibsURLOverride", "FMLLibsURL" }, "");
            m_settings->registerSetting("MojangDownloadsMirrorURL", "");  // For replacing URLs in version JSON
            m_settings->registerSetting("JSAPIOrder", QStringList{});
            m_settings->registerSetting("JSAPIDisabled", QStringList{});
            m_settings->registerSetting("JSAPIMirrorCategoryDisabled", QStringList{});

            QUrl librariesUrl(m_settings->get("LibrariesURL").toString());
            // get rid of invalid libraries urls
            if (!librariesUrl.isEmpty() &&
                (!librariesUrl.isValid() || (librariesUrl.scheme() != "http" && librariesUrl.scheme() != "https"))) {
                m_settings->reset("LibrariesURL");
            }

            QUrl fmlLibsUrl(m_settings->get("LegacyFMLLibsURLOverride").toString());
            // get rid of invalid fml libs urls
            if (!fmlLibsUrl.isEmpty() && (!fmlLibsUrl.isValid() || (fmlLibsUrl.scheme() != "http" && fmlLibsUrl.scheme() != "https"))) {
                m_settings->reset("LegacyFMLLibsURLOverride");
            }

            QUrl mojangDownloadsMirrorUrl(m_settings->get("MojangDownloadsMirrorURL").toString());
            // get rid of invalid mojang downloads mirror urls
            if (!mojangDownloadsMirrorUrl.isEmpty() &&
                (!mojangDownloadsMirrorUrl.isValid() ||
                 (mojangDownloadsMirrorUrl.scheme() != "http" && mojangDownloadsMirrorUrl.scheme() != "https"))) {
                m_settings->reset("MojangDownloadsMirrorURL");
            }

            for (const auto& key : { QStringLiteral("ModrinthMirrorURL"), QStringLiteral("CurseForgeMirrorURL") }) {
                const QUrl customApiUrl(m_settings->get(key).toString());
                if (!customApiUrl.isEmpty() && (!customApiUrl.isValid() || (customApiUrl.scheme() != "http" && customApiUrl.scheme() != "https")))
                    m_settings->reset(key);
            }
        }

        m_settings->registerSetting("CloseAfterLaunch", false);
        m_settings->registerSetting("QuitAfterGameStop", false);

        m_settings->registerSetting("Env", "{}");

        m_settings->registerSetting("AssetVerificationMode", AssetVerificationMode::CheckExistence);
        m_settings->registerSetting("AssetCacheExpiryDays", 7);

        // Custom Microsoft Authentication Client ID
        m_settings->registerSetting("MSAClientIDOverride", "");

        // Custom Flame API Key
        {
            m_settings->registerSetting("CFKeyOverride", "");
            m_settings->registerSetting("FlameKeyOverride", "");

            QString flameKey = m_settings->get("CFKeyOverride").toString();

            if (!flameKey.isEmpty())
                m_settings->set("FlameKeyOverride", flameKey);
            m_settings->reset("CFKeyOverride");
        }
        m_settings->registerSetting("FallbackMRBlockedMods", true);
        m_settings->registerSetting("CurseForgeModrinthFallback", false);
        m_settings->registerSetting("ModrinthToken", "");
        m_settings->registerSetting("UserAgentOverride", "");

        // FTBApp instances
        m_settings->registerSetting("FTBAppInstancesPath", "");

        // Custom Technic Client ID
        m_settings->registerSetting("TechnicClientID", "");

        // Terracotta P2P settings
        m_settings->registerSetting("TerracottaServerURL", "");
        m_settings->registerSetting("TerracottaPollInterval", 1000);
        m_settings->registerSetting("TerracottaMaxLogLines", 1000);
        m_settings->registerSetting("TerracottaStopOnClose", true);
        m_settings->registerSetting("TerracottaPlayerName", "");

        // YukariConnect P2P settings
        m_settings->registerSetting("YukariConnectServerURL", "");
        m_settings->registerSetting("YukariConnectPollInterval", 1000);
        m_settings->registerSetting("YukariConnectMaxLogLines", 1000);
        m_settings->registerSetting("YukariConnectStopOnClose", true);

        // Init page provider
        {
            m_globalSettingsProvider = std::make_unique<GenericPageProvider>(tr("Settings"));
            m_globalSettingsProvider->addPage<LauncherPage>();
            m_globalSettingsProvider->addPage<InstanceStoresPage>();
            m_globalSettingsProvider->addPage<LanguagePage>();
            m_globalSettingsProvider->addPage<AppearancePage>();
            m_globalSettingsProvider->addPage<MinecraftPage>();
            m_globalSettingsProvider->addPage<JavaPage>();
            m_globalSettingsProvider->addPage<AccountListPage>();
            m_globalSettingsProvider->addPage<YggdrasilPage>();
            m_globalSettingsProvider->addPage<APIPage>();
            m_globalSettingsProvider->addPage<AssetsPage>();
            m_globalSettingsProvider->addPage<Aria2Page>();
            m_globalSettingsProvider->addPage<LunaDownloadPage>();
            m_globalSettingsProvider->addPage<AuthlibInjectorPage>();
            m_globalSettingsProvider->addPage<Nide8AuthPage>();
            m_globalSettingsProvider->addPage<TerracottaPage>();
            m_globalSettingsProvider->addPage<YukariConnectPage>();
            m_globalSettingsProvider->addPage<ExternalToolsPage>();
            m_globalSettingsProvider->addPage<ProxyPage>();
        }

        PixmapCache::setInstance(new PixmapCache(this));

        qInfo() << "<> Settings loaded.";
    }

#ifndef QT_NO_ACCESSIBILITY
    QAccessible::installFactory(groupViewAccessibleFactory);
#endif /* !QT_NO_ACCESSIBILITY */

    // initialize network access and proxy setup
    {
        m_network.reset(new QNetworkAccessManager());
        QString proxyTypeStr = settings()->get("ProxyType").toString();
        QString addr = settings()->get("ProxyAddr").toString();
        int port = settings()->get("ProxyPort").value<qint16>();
        QString user = settings()->get("ProxyUser").toString();
        QString pass = settings()->get("ProxyPass").toString();
        updateProxySettings(proxyTypeStr, addr, port, user, pass);
        qInfo() << "<> Network done.";
    }

    // load translations
    {
        m_translations.reset(new TranslationsModel("translations"));
        auto bcp47Name = m_settings->get("Language").toString();
        m_translations->selectLanguage(bcp47Name);
        qInfo() << "Your language is" << bcp47Name;
        qInfo() << "<> Translations loaded.";
    }

    // Instance icons
    {
        auto setting = APPLICATION->settings()->getSetting("IconsDir");
        QStringList instFolders = { ":/icons/multimc/32x32/instances/", ":/icons/multimc/50x50/instances/",
                                    ":/icons/multimc/128x128/instances/", ":/icons/multimc/scalable/instances/" };
        m_icons.reset(new IconList(instFolders, setting->get().toString()));
        connect(setting.get(), &Setting::SettingChanged,
                [this](const Setting&, QVariant value) { m_icons->directoryChanged(value.toString()); });
        qInfo() << "<> Instance icons initialized.";
    }

    // A NeoUI backend may later open Classic in the same process.
    if (!isHeadless()) themeManager();

#ifdef Q_OS_MACOS
    // for macOS: getting directory settings will generate URL security-scoped bookmarks if needed and not present
    // this facilitates a smooth transition from a non-sandboxed version of the launcher, that likely can access the directory,
    // and a sandboxed version that can't access the directory without a bookmark
    // this section can likely be removed once the sandboxed version has been released for a while and migrations aren't done anymore
    {
        m_settings->get("InstanceDir");
        m_settings->get("CentralModsDir");
        m_settings->get("IconsDir");
        m_settings->get("DownloadsDir");
        m_settings->get("SkinsDir");
        m_settings->get("JavaDir");
        m_settings->get("TemplateDir");
    }
#endif

    // initialize and load all instances
    {
        auto InstDirSetting = m_settings->getSetting("InstanceDir");
        const auto registryPath = QDir::current().filePath(QStringLiteral("instance-stores.json"));
        QString registryError;
        m_instanceStores = std::make_unique<InstanceStoreRegistry>(InstanceStoreRegistry::load(registryPath, &registryError));
        const auto originalStores = m_instanceStores->toJson();
        if (!registryError.isEmpty())
            qWarning() << "Could not load instance store registry:" << registryError;

        // Migrate the legacy single InstanceDir setting into the registry on
        // first use. The setting remains as a compatibility alias for older
        // integrations and the Classic UI path editor.
        if (m_instanceStores->stores().isEmpty()) {
            InstanceStore legacy;
            legacy.name = tr("Legacy Prism instances");
            legacy.path = m_settings->get("InstanceDir").toString();
            legacy.format = InstanceStoreFormat::Prism;
            legacy.origin = InstanceStoreOrigin::User;
            legacy.enabled = true;
            legacy.writable = true;
            m_instanceStores->addOrUpdate(std::move(legacy));
        }
        const auto lunaInstances = m_portable ? InstanceStoreRegistry::portableInstancesPath(m_rootPath)
                                              : m_settings->get("InstanceDir").toString();
        const auto vanillaPath = QFileInfo(lunaInstances).absoluteDir().absoluteFilePath(QStringLiteral("vanilla-instances"));
        if (QDir().mkpath(vanillaPath)) {
            const QString id = QStringLiteral("luna-vanilla");
            if (auto* existing = m_instanceStores->find(id)) {
                existing->path = vanillaPath;
            } else {
                InstanceStore vanilla;
                vanilla.id = id;
                vanilla.name = tr("原版格式实例");
                vanilla.path = vanillaPath;
                vanilla.format = InstanceStoreFormat::VanillaCompatible;
                m_instanceStores->addOrUpdate(std::move(vanilla));
            }
        } else {
            qWarning() << "Could not create vanilla instance directory:" << vanillaPath;
        }
        m_instanceStores->normalize(m_rootPath, m_portable);
        if (m_instanceStores->toJson() != originalStores && !m_instanceStores->save(registryPath, &registryError) && !registryError.isEmpty())
            qWarning() << "Could not save instance store registry:" << registryError;

        QStringList prismDirs;
        for (const auto& store : m_instanceStores->stores()) {
            if (store.enabled && store.isPrism())
                prismDirs.append(store.path);
        }
        if (prismDirs.isEmpty() && m_instanceStores->defaultStore())
            prismDirs.append(m_instanceStores->defaultStore()->path);
        if (prismDirs.isEmpty())
            prismDirs.append(m_settings->get("InstanceDir").toString());

        qInfo() << "Instance stores            : " << prismDirs;
        for (const auto& instDir : prismDirs) {
            if (FS::checkProblemticPathJava(QDir(instDir)))
                qWarning() << "An instance path contains '!' and this is known to cause java problems:" << instDir;
        }
        m_instances.reset(new InstanceList(m_settings.get(), prismDirs, this));
        QList<QPair<QString, QString>> vanillaStores;
        for (const auto& store : m_instanceStores->stores()) {
            if (store.enabled && store.isVanillaCompatible())
                vanillaStores.append({ store.id, store.path });
        }
        m_instances->setVanillaStores(vanillaStores);
        connect(InstDirSetting.get(), &Setting::SettingChanged, m_instances.get(), &InstanceList::on_InstFolderChanged);
        // Provenance recognizers must be available before the first external
        // store scan. They are independent from the resource-provider cache.
        JSExternalLauncherRecognizerRuntime::initialize(LauncherResources::searchPaths(QStringLiteral("external-launchers")));
        qInfo() << "Loading Instances...";
        m_instances->loadList();
        qInfo() << "<> Instances loaded.";
    }

    // and accounts
    {
        m_accounts.reset(new AccountList(this));
        qInfo() << "Loading accounts...";
        m_accounts->setListFilePath("accounts.json", true);
        m_accounts->loadList();
        if (!m_cliOptions.isHeadless())
            m_accounts->fillQueue();
        qInfo() << "<> Accounts loaded.";
    }

    // init the http meta cache
    {
        m_metacache.reset(new HttpMetaCache("metacache"));
        m_metacache->addBase("asset_indexes", QDir("assets/indexes").absolutePath());
        m_metacache->addBase("libraries", QDir("libraries").absolutePath());
        m_metacache->addBase("fmllibs", QDir("mods/minecraftforge/libs").absolutePath());
        m_metacache->addBase("general", QDir("cache").absolutePath());
        m_metacache->addBase("ATLauncherPacks", QDir("cache/ATLauncherPacks").absolutePath());
        m_metacache->addBase("FTBPacks", QDir("cache/FTBPacks").absolutePath());
        m_metacache->addBase("TechnicPacks", QDir("cache/TechnicPacks").absolutePath());
        m_metacache->addBase("FlamePacks", QDir("cache/FlamePacks").absolutePath());
        m_metacache->addBase("FlameMods", QDir("cache/FlameMods").absolutePath());
        m_metacache->addBase("ModrinthPacks", QDir("cache/ModrinthPacks").absolutePath());
        m_metacache->addBase("ModrinthModpacks", QDir("cache/ModrinthModpacks").absolutePath());
        m_metacache->addBase("HangarPlugins", QDir("cache/HangarPlugins").absolutePath());
        m_metacache->addBase("translations", QDir("translations").absolutePath());
        m_metacache->addBase("meta", QDir("meta").absolutePath());
        m_metacache->addBase("java", QDir("cache/java").absolutePath());
        m_metacache->addBase("feed", QDir("cache/feed").absolutePath());

        m_metacache->setCacheDownloadArtifacts(m_settings->get("CacheDownloadArtifacts").toBool());
        connect(m_settings.get(), &SettingsObject::SettingChanged, m_metacache.get(), [this](const Setting& setting, QVariant value) {
            if (setting.id() == "CacheDownloadArtifacts") m_metacache->setCacheDownloadArtifacts(value.toBool());
        });
        connect(m_settings.get(), &SettingsObject::settingReset, m_metacache.get(), [this](const Setting& setting) {
            if (setting.id() == "CacheDownloadArtifacts") m_metacache->setCacheDownloadArtifacts(false);
        });
        m_metacache->Load();
        Meta::registerBuiltinProviders();
        qInfo() << "<> Cache initialized.";
    }

    if (qEnvironmentVariableIsEmpty("LUNA_DISABLE_BACKGROUND_DOWNLOADS")) {
        // Short-lived MCP probes should not start background transfers during teardown.
        auto preload = [this] {
            Meta::preloadProviderLists();
            m_translations->downloadIndex();
        };
        if (m_cliOptions.mcp)
            QTimer::singleShot(2000, this, preload);
        else
            preload();
    }

    // FIXME: what to do with these?
    m_profilers.insert("jprofiler", std::shared_ptr<BaseProfilerFactory>(new JProfilerFactory()));
    m_profilers.insert("jvisualvm", std::shared_ptr<BaseProfilerFactory>(new JVisualVMFactory()));
    m_profilers.insert("generic", std::shared_ptr<BaseProfilerFactory>(new GenericProfilerFactory()));
    for (auto profiler : m_profilers.values()) {
        profiler->registerSettings(m_settings.get());
    }

    // Create the MCEdit thing... why is this here?
    {
        m_mcedit.reset(new MCEditTool(m_settings.get()));
    }

#ifdef Q_OS_MACOS
    connect(this, &Application::clickedOnDock, [this]() { this->showMainWindow(); });
#endif

    connect(this, &Application::aboutToQuit, [this]() {
        qDebug() << "Application::aboutToQuit - Starting cleanup";
        Meta::cancelProviderPreloads();
        if (m_translations)
            m_translations->cancelDownloads();
        if (m_instances) {
            // Stop all running server instances before saving
            for (int i = 0; i < m_instances->count(); ++i) {
                auto instance = m_instances->at(i);
                if (instance && instance->isRunning()) {
                    qDebug() << "Application::aboutToQuit - Stopping running instance:" << instance->id();
                    // Try to stop the server if it's a ServerInstance
                    auto serverInstance = dynamic_cast<ServerInstance*>(instance);
                    if (serverInstance) {
                        if (!serverInstance->stopServer(false))
                            serverInstance->stopServer(true);
                    }
                }
            }
            // save any remaining instance state
            m_instances->saveNow();
        }
        Net::Aria2Manager::instance()->shutdown();

        if (logFile) {
            logFile->flush();
            logFile->close();
        }
        qDebug() << "Application::aboutToQuit - Cleanup complete";
    });

    updateCapabilities();

    detectLibraries();

    if (m_cliOptions.isHeadless()) {
        if (deferInitialSettingsSave)
            static_cast<INISettingsObject*>(m_settings.get())->resumeSaveWithoutFlush();
        m_status = Application::Initialized;
        if (m_cliOptions.mcp) {
            QElapsedTimer sessionTimer;
            sessionTimer.start();
            m_mcpListener = McpServer::listenForNeoUi(appID.toString(), this);
#ifdef Q_OS_ANDROID
            // QtService has no stdin. Only bound Tauri clients own MCP sessions.
            if (!m_mcpListener) {
                m_status = Application::Failed;
                return;
            }
#else
            const auto listenMs = sessionTimer.restart();
            auto* server = createMcpSession();
            if (StartupDiagnostics::enabled())
                qInfo() << "[Startup][MCP] listen ms" << listenMs << "session ms" << sessionTimer.elapsed();
            connect(server, &McpServer::stdioClosed, this, [this] { m_exitWhenIdle = true; });
            QMetaObject::invokeMethod(server, &McpServer::start, Qt::QueuedConnection);
            replayClassicMessages();
#endif
        } else if (m_cliOptions.tui) {
            auto controller = new TuiController(this);
            QMetaObject::invokeMethod(controller, &TuiController::run, Qt::QueuedConnection);
        } else {
            auto controller = new CliController(m_cliOptions, this);
            QMetaObject::invokeMethod(controller, &CliController::run, Qt::QueuedConnection);
        }
        return;
    }

    m_mcpListener = McpServer::listenForNeoUi(appID.toString(), this);

    // check update locks
    {
        auto update_log_path = FS::PathCombine(m_dataPath, "logs", "prism_launcher_update.log");

        auto update_lock = QFileInfo(FS::PathCombine(m_dataPath, ".prism_launcher_update.lock"));
        if (update_lock.exists()) {
            auto [timestamp, from, to, target, data_path] = read_lock_File(update_lock.absoluteFilePath());
            auto infoMsg = tr("This installation has a update lock file present at: %1\n"
                              "\n"
                              "Timestamp: %2\n"
                              "Updating from version %3 to %4\n"
                              "Target install path: %5\n"
                              "Data Path: %6"
                              "\n"
                              "This likely means that a update attempt failed. Please ensure your installation is in working order before "
                              "proceeding.\n"
                              "Check the Luna Launcher updater log at: \n"
                              "%7\n"
                              "for details on the last update attempt.\n"
                              "\n"
                              "To delete this lock and proceed select \"Ignore\" below.")
                               .arg(update_lock.absoluteFilePath())
                               .arg(timestamp.toString(Qt::ISODate), from, to, target, data_path)
                               .arg(update_log_path);
            auto msgBox = QMessageBox(QMessageBox::Warning, tr("Update In Progress"), infoMsg, QMessageBox::Ignore | QMessageBox::Abort);
            msgBox.setDefaultButton(QMessageBox::Abort);
            msgBox.setModal(true);
            msgBox.setDetailedText(FS::read(update_log_path));
            msgBox.setMinimumWidth(460);
            msgBox.adjustSize();
            auto res = msgBox.exec();
            switch (res) {
                case QMessageBox::Ignore: {
                    FS::deletePath(update_lock.absoluteFilePath());
                    break;
                }
                case QMessageBox::Abort:
                    [[fallthrough]];
                default: {
                    qDebug() << "Exiting because update lockfile is present";
                    QMetaObject::invokeMethod(this, []() { exit(1); }, Qt::QueuedConnection);
                    return;
                }
            }
        }

        auto update_fail_marker = QFileInfo(FS::PathCombine(m_dataPath, ".prism_launcher_update.fail"));
        if (update_fail_marker.exists()) {
            auto infoMsg = tr("An update attempt failed\n"
                              "\n"
                              "Please ensure your installation is in working order before "
                              "proceeding.\n"
                              "Check the Luna Launcher updater log at: \n"
                              "%1\n"
                              "for details on the last update attempt.")
                               .arg(update_log_path);
            auto msgBox = QMessageBox(QMessageBox::Warning, tr("Update Failed"), infoMsg, QMessageBox::Ignore | QMessageBox::Abort);
            msgBox.setDefaultButton(QMessageBox::Abort);
            msgBox.setModal(true);
            msgBox.setDetailedText(FS::read(update_log_path));
            msgBox.setMinimumWidth(460);
            msgBox.adjustSize();
            auto res = msgBox.exec();
            switch (res) {
                case QMessageBox::Ignore: {
                    FS::deletePath(update_fail_marker.absoluteFilePath());
                    break;
                }
                case QMessageBox::Abort:
                    [[fallthrough]];
                default: {
                    qDebug() << "Exiting because update lockfile is present";
                    QMetaObject::invokeMethod(this, []() { exit(1); }, Qt::QueuedConnection);
                    return;
                }
            }
        }

        auto update_success_marker = QFileInfo(FS::PathCombine(m_dataPath, ".lunalauncher_update.success"));
        if (update_success_marker.exists()) {
            auto infoMsg = tr("Update succeeded\n"
                              "\n"
                              "You are now running %1 .\n"
                              "Check the Luna Launcher updater log at: \n"
                              "%2\n"
                              "for details.")
                               .arg(BuildConfig.printableVersionString())
                               .arg(update_log_path);
            auto msgBox = new QMessageBox(QMessageBox::Information, tr("Update Succeeded"), infoMsg, QMessageBox::Ok);
            msgBox->setDefaultButton(QMessageBox::Ok);
            msgBox->setDetailedText(FS::read(update_log_path));
            msgBox->setAttribute(Qt::WA_DeleteOnClose);
            msgBox->setMinimumWidth(460);
            msgBox->adjustSize();
            msgBox->open();
            FS::deletePath(update_success_marker.absoluteFilePath());
        }
    }

    // notify user if /tmp is mounted with `noexec` (#1693)
    QString jvmArgs = m_settings->get("JvmArgs").toString();
    if (jvmArgs.indexOf("java.io.tmpdir") == -1) { /* java.io.tmpdir is a valid workaround, so don't annoy */
        bool is_tmp_noexec = false;

#if defined(Q_OS_LINUX)

        struct statvfs tmp_stat;
        statvfs("/tmp", &tmp_stat);
        is_tmp_noexec = tmp_stat.f_flag & ST_NOEXEC;

#elif defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)

        struct statfs tmp_stat;
        statfs("/tmp", &tmp_stat);
        is_tmp_noexec = tmp_stat.f_flags & MNT_NOEXEC;

#endif

        if (is_tmp_noexec) {
            auto infoMsg =
                tr("Your /tmp directory is currently mounted with the 'noexec' flag enabled.\n"
                   "Some versions of Minecraft may not launch.\n"
                   "\n"
                   "You may solve this issue by remounting /tmp as 'exec' or setting "
                   "the java.io.tmpdir JVM argument to a writeable directory in a "
                   "filesystem where the 'exec' flag is set (e.g., /home/user/.local/tmp)\n");
            auto msgBox = new QMessageBox(QMessageBox::Information, tr("Incompatible system configuration"), infoMsg, QMessageBox::Ok);
            msgBox->setDefaultButton(QMessageBox::Ok);
            msgBox->setAttribute(Qt::WA_DeleteOnClose);
            msgBox->setMinimumWidth(460);
            msgBox->adjustSize();
            msgBox->open();
        }
    }

    if (DesktopServices::desktopEnvironment() == "gamescope") {
        installEventFilter(new ToolTipFilter);
    }

    QElapsedTimer setupTimer;
    setupTimer.start();
    QTimer::singleShot(0, this, &Application::loadBundledFonts);
    if (createSetupWizard()) {
        return;
    }

    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup] Setup checks ms" << setupTimer.restart();
    }
    themeManager()->applyCurrentlySelectedTheme(true);
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup] Theme application ms" << setupTimer.elapsed();
    }
    logStartupMemory("after initial theme application");
    performMainStartupAction();
}

ThemeManager* Application::themeManager() const
{
    if (!m_themeManager) {
#ifdef Q_OS_WIN32
        // Resolve Linux font names used by bundled SVGs before Qt paints them.
        const auto family = QApplication::font().family();
        for (const auto& alias : { QStringLiteral("sans"), QStringLiteral("Nimbus Sans L"), QStringLiteral("Liberation Sans") })
            QFont::insertSubstitution(alias, family.isEmpty() ? QStringLiteral("Segoe UI") : family);
#endif
        m_themeManager = std::make_unique<ThemeManager>();
    }
    return m_themeManager.get();
}

void Application::loadBundledFonts()
{
    QElapsedTimer elapsed;
    elapsed.start();
    qsizetype candidates = 0;
    qsizetype loaded = 0;
    qsizetype failed = 0;
    qint64 candidateBytes = 0;
    qint64 loadedBytes = 0;
    // Load custom fonts from the unified runtime resource search path.
    {
        for (const QString& path : LauncherResources::searchPaths(QStringLiteral("fonts"))) {
            QDir fontDir(path);
            if (fontDir.exists()) {
                qInfo() << "Loading fonts from" << path;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                const QStringList cjkFiles{ "SourceHanSansSC-Regular.otf", "PlangothicP1-Regular.ttf", "PlangothicP2-Regular.ttf" };
                QStringList cjkFamilies(cjkFiles.size());
#endif
                QDirIterator it(path, QStringList() << "*.ttf" << "*.otf", QDir::Files);
                while (it.hasNext()) {
                    QString fontPath = it.next();
                    const QFileInfo fontInfo(fontPath);
                    const auto fontBytes = fontInfo.size();
                    ++candidates;
                    candidateBytes += fontBytes;
                    QElapsedTimer fontTimer;
                    fontTimer.start();
                    int fontId = QFontDatabase::addApplicationFont(fontPath);
                    const auto fontLoadMs = fontTimer.elapsed();
                    if (fontId != -1) {
                        ++loaded;
                        loadedBytes += fontBytes;
                        if (StartupDiagnostics::enabled()) {
                            qInfo() << "[Startup][Fonts] Bundled font registered" << fontInfo.fileName()
                                    << "bytes" << fontBytes << "ms" << fontLoadMs;
                        }
                        if (StartupDiagnostics::enabled()) {
                            qDebug() << "Loaded font:" << fontPath;
                        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                        const auto index = cjkFiles.indexOf(it.fileName());
                        if (index >= 0) cjkFamilies[index] = QFontDatabase::applicationFontFamilies(fontId).value(0);
#endif
                    } else {
                        ++failed;
                        qWarning() << "[Startup][Fonts] Bundled font registration failed" << fontInfo.fileName()
                                   << "bytes" << fontBytes << "ms" << fontLoadMs;
                    }
                }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                cjkFamilies.removeAll(QString());
                if (!cjkFamilies.isEmpty()) {
                    for (const auto script : { QChar::Script_Han, QChar::Script_Hiragana, QChar::Script_Katakana,
                                               QChar::Script_Hangul, QChar::Script_Bopomofo }) {
                        auto families = QFontDatabase::applicationFallbackFontFamilies(script);
                        families.append(cjkFamilies);
                        families.removeDuplicates();
                        QFontDatabase::setApplicationFallbackFontFamilies(script, families);
                    }
                }
#endif
                break;
            }
        }
    }
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Fonts] Bundled font scan total ms" << elapsed.elapsed()
                << "candidates" << candidates << "loaded" << loaded << "failed" << failed
                << "candidate bytes" << candidateBytes << "loaded bytes" << loadedBytes;
    }
    logStartupMemory("after bundled font registration");
}

bool Application::createSetupWizard()
{
    bool javaRequired = [this]() {
        if (BuildConfig.JAVA_DOWNLOADER_ENABLED && settings()->get("AutomaticJavaDownload").toBool()) {
            return false;
        }
        bool ignoreJavaWizard = settings()->get("IgnoreJavaWizard").toBool();
        if (ignoreJavaWizard) {
            return false;
        }
        QString currentHostName = QHostInfo::localHostName();
        QString oldHostName = settings()->get("LastHostname").toString();
        if (currentHostName != oldHostName) {
            settings()->set("LastHostname", currentHostName);
            return true;
        }
        QString currentJavaPath = settings()->get("JavaPath").toString();
        QString actualPath = FS::ResolveExecutable(currentJavaPath);
        return actualPath.isNull();
    }();
    bool askjava = BuildConfig.JAVA_DOWNLOADER_ENABLED && !javaRequired && !settings()->get("AutomaticJavaDownload").toBool() &&
                   !settings()->get("AutomaticJavaSwitch").toBool() && !settings()->get("UserAskedAboutAutomaticJavaDownload").toBool();
    bool languageRequired = settings()->get("Language").toString().isEmpty();
    bool pasteInterventionRequired = settings()->get("PastebinURL") != "";

    // Managed appearance packages (including KDE global themes) are
    // registered lazily by AppearanceService.  The setup wizard is created
    // before the normal startup theme is applied, so checking the legacy
    // settings first would treat a persisted `managed-...` theme as missing
    // on every launch and add the Appearance page again.  Constructing the
    // service here only reloads its catalog and registers the components; it
    // does not apply or mutate the selected appearance.  The existing
    // validity checks below can then correctly recognize installed package
    // themes while retaining the first-run behavior for empty settings.
    themeManager()->appearance();
    bool validWidgets = themeManager()->isValidApplicationTheme(settings()->get("ApplicationTheme").toString());
    bool validIcons = themeManager()->isValidIconTheme(settings()->get("IconTheme").toString());
    bool login = !m_accounts->anyAccountIsValid() && capabilities() & Application::SupportsMSA;
    bool themeInterventionRequired = !validWidgets || !validIcons;
    bool wizardRequired = javaRequired || languageRequired || pasteInterventionRequired || themeInterventionRequired || askjava || login;
    if (wizardRequired) {
        // set default theme after going into theme wizard
        if (!validIcons)
            settings()->set("IconTheme", QString("pe_colored"));
        if (!validWidgets) {
#if defined(Q_OS_WIN32) && QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
            const QString style =
                QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark ? QStringLiteral("dark") : QStringLiteral("bright");
#else
            const QString style = QStringLiteral("system");
#endif

            settings()->set("ApplicationTheme", style);
        }

        themeManager()->applyCurrentlySelectedTheme(true);

        m_setupWizard = new SetupWizard(nullptr);
        if (languageRequired) {
            m_setupWizard->addPage(new LanguageWizardPage(m_setupWizard));
        }

        if (javaRequired) {
            m_setupWizard->addPage(new JavaWizardPage(m_setupWizard));
        } else if (askjava) {
            m_setupWizard->addPage(new AutoJavaWizardPage(m_setupWizard));
        }

        if (pasteInterventionRequired) {
            m_setupWizard->addPage(new PasteWizardPage(m_setupWizard));
        }

        if (themeInterventionRequired) {
            m_setupWizard->addPage(new ThemeWizardPage(m_setupWizard));
        }

        if (login) {
            m_setupWizard->addPage(new LoginWizardPage(m_setupWizard));
        }
        connect(m_setupWizard, &QDialog::finished, this, &Application::setupWizardFinished);
        m_setupWizard->show();
    }

    return wizardRequired || login;
}

bool Application::updaterEnabled()
{
#if defined(Q_OS_MAC) && defined(SPARKLE_ENABLED)
    return BuildConfig.UPDATER_ENABLED;
#elif defined(Q_OS_LINUX)
    return BuildConfig.UPDATER_ENABLED && (!AppImageUpdate::runningImage(QCoreApplication::applicationDirPath()).isEmpty() ||
        !LinuxPortable::runningRoot(QCoreApplication::applicationDirPath()).isEmpty()) &&
        QFileInfo(FS::PathCombine(m_rootPath, updaterBinaryName())).isFile();
#else
    return BuildConfig.UPDATER_ENABLED && QFileInfo(FS::PathCombine(m_rootPath, updaterBinaryName())).isFile();
#endif
}

QString Application::updaterBinaryName()
{
    auto exe_name = QStringLiteral("%1_updater").arg(BuildConfig.LAUNCHER_APP_BINARY_NAME);
#if defined Q_OS_WIN32
    exe_name.append(".exe");
#elif defined(Q_OS_MAC)
    exe_name.prepend("Contents/MacOS/");
#else
    exe_name.prepend("bin/");
#endif
    return exe_name;
}

bool Application::event(QEvent* event)
{
#ifdef Q_OS_MACOS
    if (event->type() == QEvent::ApplicationStateChange) {
        auto ev = static_cast<QApplicationStateChangeEvent*>(event);

        if (m_prevAppState == Qt::ApplicationActive && ev->applicationState() == Qt::ApplicationActive) {
            emit clickedOnDock();
        }
        m_prevAppState = ev->applicationState();
    }
#endif

    if (event->type() == QEvent::FileOpen) {
        if (!m_mainWindow) {
            showMainWindow(false);
        }
        auto ev = static_cast<QFileOpenEvent*>(event);
        m_mainWindow->processURLs({ ev->url() });
    }

    return QApplication::event(event);
}

void Application::setupWizardFinished(int status)
{
    qDebug() << "Wizard result =" << status;
    performMainStartupAction();
}

void Application::performMainStartupAction()
{
    m_status = Application::Initialized;
    if (!m_instanceIdToLaunch.isEmpty()) {
        auto inst = instances()->getInstanceByIdOrUuid(m_instanceIdToLaunch);
        if (inst) {
            MinecraftTarget::Ptr targetToJoin = nullptr;
            MinecraftAccountPtr accountToUse = nullptr;

            qDebug() << "<> Instance" << m_instanceIdToLaunch << "launching";
            if (!m_serverToJoin.isEmpty()) {
                // FIXME: validate the server string
                targetToJoin.reset(new MinecraftTarget(MinecraftTarget::parse(m_serverToJoin, false)));
                qDebug() << "   Launching with server" << m_serverToJoin;
            } else if (!m_worldToJoin.isEmpty()) {
                targetToJoin.reset(new MinecraftTarget(MinecraftTarget::parse(m_worldToJoin, true)));
                qDebug() << "   Launching with world" << m_worldToJoin;
            }

            if (!m_profileToUse.isEmpty()) {
                accountToUse = accounts()->getAccountByProfileName(m_profileToUse);
                if (!accountToUse) {
                    return;
                }
                qDebug() << "   Launching with account" << m_profileToUse;
            }

            launch(inst, m_launchOffline ? LaunchMode::Offline : LaunchMode::Normal, targetToJoin, accountToUse, m_offlineName);

            if (!m_showMainWindow) {
                return;
            }
        }
    }
    if (!m_instanceIdToShowWindowOf.isEmpty()) {
        auto inst = instances()->getInstanceByIdOrUuid(m_instanceIdToShowWindowOf);
        if (inst) {
            qDebug() << "<> Showing window of instance " << m_instanceIdToShowWindowOf;
            showInstanceWindow(inst);
            return;
        }
    }
    if (!m_mainWindow) {
        // normal main window
        showMainWindow(false);
        qDebug() << "<> Main window shown.";
    }

    // initialize the updater
    if (updaterEnabled()) {
        qDebug() << "Initializing updater";
#if defined(Q_OS_MAC) && defined(SPARKLE_ENABLED)
        m_updater.reset(new MacSparkleUpdater());
#else
        m_updater.reset(new PrismExternalUpdater(m_mainWindow, m_rootPath, m_dataPath));
#endif
        qDebug() << "<> Updater started.";
    }

    {  // delete instances tmp dirctory
        auto instDir = m_settings->get("InstanceDir").toString();
        const QString tempRoot = FS::PathCombine(instDir, ".tmp");
        FS::deletePath(tempRoot);
    }

    if (!m_urlsToImport.isEmpty()) {
        qDebug() << "<> Importing from url:" << m_urlsToImport;
        m_mainWindow->processURLs(m_urlsToImport);
    }
}

void Application::showFatalErrorMessage(const QString& title, const QString& content)
{
    m_status = Application::Failed;
    if (m_cliOptions.isHeadless()) {
        std::cerr << title.toStdString() << "\n" << content.toStdString() << "\n";
        return;
    }
    auto dialog = CustomMessageBox::selectable(nullptr, title, content, QMessageBox::Critical);
    dialog->exec();
}

Application::~Application()
{
    // QObject children would otherwise outlive the application model members.
    delete m_mcpListener;
    m_mcpListener = nullptr;
    while (!m_mcpSessions.isEmpty()) {
        auto* session = *m_mcpSessions.begin();
        m_mcpSessions.remove(session);
        disconnect(session, nullptr, this, nullptr);
        delete session;
    }
    // Shut down logger by setting the logger function to nothing
    qInstallMessageHandler(nullptr);

#if defined Q_OS_WIN32
    // Detach from Windows console
    if (consoleAttached) {
        fclose(stdout);
        fclose(stdin);
        fclose(stderr);
        FreeConsole();
    }
#endif
}

void Application::replayClassicMessages()
{
    for (const auto& message : std::as_const(m_pendingClassicMessages))
        QTimer::singleShot(0, this, [this, message] { messageReceived(message); });
    m_pendingClassicMessages.clear();
}

void Application::messageReceived(const QByteArray& message)
{
    ApplicationMessage received;
    if (auto parsed = received.parse(message); !parsed) {
        qWarning() << "Ignoring invalid application message:" << parsed.error();
        return;
    }

    auto& command = received.command;

    if ((m_cliOptions.mcp && status() == StartingUp) || m_openingMainWindow) {
        // LocalPeer can acknowledge an activation during a startup event loop.
        m_pendingClassicMessages.append(message);
        return;
    }
    if (status() != Initialized) {
        bool isLoginAtempt = false;
        if (command == "import") {
            QString url = received.args["url"];
            isLoginAtempt = !url.isEmpty() && normalizeImportUrl(url).scheme() == BuildConfig.LAUNCHER_APP_BINARY_NAME;
        }
        if (!isLoginAtempt) {
            qDebug() << "Received message" << message << "while still initializing. It will be ignored.";
            return;
        }
    }

    if (command == "activate") {
        showMainWindow();
    } else if (command == "import") {
        QString url = received.args["url"];
        if (url.isEmpty()) {
            qWarning() << "Received" << command << "message without a zip path/URL.";
            return;
        }
        if (!m_mainWindow) {
            showMainWindow(false);
        }
        m_mainWindow->processURLs({ normalizeImportUrl(url) });
    } else if (command == "launch") {
        QString id = received.args["id"];
        QString server = received.args["server"];
        QString world = received.args["world"];
        QString profile = received.args["profile"];
        bool offline = received.args["offline_enabled"] == "true";
        QString offlineName = received.args["offline_name"];

        InstancePtr instance;
        if (!id.isEmpty()) {
            instance = instances()->getInstanceByIdOrUuid(id);
            if (!instance) {
                qWarning() << "Launch command requires an valid instance ID. " << id << "resolves to nothing.";
                return;
            }
        } else {
            qWarning() << "Launch command called without an instance ID...";
            return;
        }

        MinecraftTarget::Ptr serverObject = nullptr;
        if (!server.isEmpty()) {
            serverObject = std::make_shared<MinecraftTarget>(MinecraftTarget::parse(server, false));
        } else if (!world.isEmpty()) {
            serverObject = std::make_shared<MinecraftTarget>(MinecraftTarget::parse(world, true));
        }
        MinecraftAccountPtr accountObject;
        if (!profile.isEmpty()) {
            accountObject = accounts()->getAccountByProfileName(profile);
            if (!accountObject) {
                qWarning() << "Launch command requires the specified profile to be valid. " << profile
                           << "does not resolve to any account.";
                return;
            }
        }

        launch(instance, offline ? LaunchMode::Offline : LaunchMode::Normal, serverObject, accountObject, offlineName);
    } else {
        qWarning() << "Received invalid message" << message;
    }
}

TranslationsModel* Application::translations()
{
    return m_translations.get();
}

JavaInstallList* Application::javalist()
{
    if (!m_javalist) {
        m_javalist.reset(new JavaInstallList());
    }
    return m_javalist.get();
}

QIcon Application::logo()
{
    // New builds expose the branding icon at the root of the resource system.
    // Keep the generated-directory path as a fallback for already-configured
    // build trees and packaged resources made before the qrc alias was added.
    auto icon = QIcon(":/" + BuildConfig.LAUNCHER_SVGFILENAME);
    if (icon.isNull())
        icon = QIcon(":/program_info/" + BuildConfig.LAUNCHER_SVGFILENAME);
    return icon;
}

bool Application::openJsonEditor(const QString& filename)
{
    const QString file = QDir::current().absoluteFilePath(filename);
    if (m_settings->get("JsonEditor").toString().isEmpty()) {
        return DesktopServices::openUrl(QUrl::fromLocalFile(file));
    } else {
        // return DesktopServices::openFile(m_settings->get("JsonEditor").toString(), file);
        return DesktopServices::run(m_settings->get("JsonEditor").toString(), { file });
    }
}

bool Application::launch(BaseInstance* instance,
                         LaunchMode mode,
                         MinecraftTarget::Ptr targetToJoin,
                         MinecraftAccountPtr accountToUse,
                         const QString& offlineName,
                         bool forceLocalYggdrasil)
{
    if (m_updateRunning) {
        qDebug() << "Cannot launch instances while an update is running. Please try again when updates are completed.";
    } else if (instance->canLaunch()) {
        QMutexLocker locker(&m_instanceExtrasMutex);
        auto& extras = m_instanceExtras[instance->id()];
        auto window = extras.window;
        if (window) {
            if (!window->saveAll()) {
                return false;
            }
        }
        auto& controller = extras.controller;
        controller.reset(new LaunchController());
        controller->setInstance(instance);
        controller->setLaunchMode(mode);
        controller->setProfiler(profilers().value(instance->settings()->get("Profiler").toString(), nullptr).get());
        controller->setTargetToJoin(targetToJoin);
        controller->setAccountToUse(accountToUse);
        controller->setOfflineName(offlineName);
        controller->setForceLocalYggdrasil(forceLocalYggdrasil);
        if (window) {
            controller->setParentWidget(window);
        } else if (m_mainWindow) {
            controller->setParentWidget(m_mainWindow);
        }
        connect(controller.get(), &LaunchController::finished, this, &Application::controllerFinished);
        addRunningInstance();
        QMetaObject::invokeMethod(controller.get(), &Task::start, Qt::QueuedConnection);
        return true;
    } else if (instance->isRunning()) {
        showInstanceWindow(instance, "console");
        return true;
    } else if (instance->canEdit()) {
        showInstanceWindow(instance);
        return true;
    }
    return false;
}

bool Application::kill(BaseInstance* instance)
{
    if (!instance->isRunning()) {
        qWarning() << "Attempted to kill instance" << instance->id() << ", which isn't running.";
        return false;
    }
    QMutexLocker locker(&m_instanceExtrasMutex);
    auto& extras = m_instanceExtras[instance->id()];
    auto controller = extras.controller.get();
    locker.unlock();
    if (controller) {
        return controller->abort();
    }
    // Headless API launches detach their controller once the game starts. The
    // instance still owns the launch task and its running game process.
    auto task = instance->getLaunchTask();
    return task && task->canAbort() && task->abort();
}

void Application::closeCurrentWindow()
{
    if (focusWindow())
        focusWindow()->close();
}

void Application::addRunningInstance()
{
    m_runningInstances++;
    if (m_runningInstances == 1) {
        emit updateAllowedChanged(false);
    }
}

void Application::subRunningInstance()
{
    if (m_runningInstances == 0) {
        qCritical() << "Something went really wrong and we now have less than 0 running instances... WTF";
        return;
    }
    m_runningInstances--;
    if (m_runningInstances == 0) {
        emit updateAllowedChanged(true);
    }
}

McpServer* Application::createMcpSession()
{
    auto* session = new McpServer(this);
    m_mcpSessions.insert(session);
    connect(session, &QObject::destroyed, this, [this, session] {
        m_mcpSessions.remove(session);
        // Defer the final decision until pending socket accepts and window
        // activations have had a chance to acquire their own host lifetime.
        if (m_mcpSessions.isEmpty() && !m_drainingMcp) {
            m_drainingMcp = true;
            QTimer::singleShot(0, this, &Application::checkMcpIdle);
        }
    });
    return session;
}

void Application::checkMcpIdle()
{
    // Session revocation can start asynchronous cancellation. Do not tear
    // down the models while an adapter is unwinding or a file job is committing.
    if (m_mcpSessions.isEmpty() && AsyncTaskRuntime::instance().hasUnfinishedTasks()) {
        QTimer::singleShot(100, this, &Application::checkMcpIdle);
        return;
    }
    m_drainingMcp = false;
    if (m_exitWhenIdle && shouldExitNow())
        exit(0);
}

bool Application::shouldExitNow() const
{
    return m_runningInstances == 0 && m_openWindows == 0 && !m_drainingMcp && m_mcpSessions.isEmpty() &&
           (!m_mcpListener || !m_mcpListener->hasPendingConnections());
}

bool Application::updatesAreAllowed()
{
    return m_runningInstances == 0;
}

void Application::updateIsRunning(bool running)
{
    m_updateRunning = running;
}

void Application::controllerFinished()
{
    auto controller = qobject_cast<LaunchController*>(sender());
    if (!controller)
        return;
    auto id = controller->id();

    QMutexLocker locker(&m_instanceExtrasMutex);
    auto& extras = m_instanceExtras.at(id);

    const bool wasSuccessful = controller->wasSuccessful();
    // on success, do...
    if (wasSuccessful && controller->instance()->settings()->get("AutoCloseConsole").toBool()) {
        if (extras.window) {
            QMetaObject::invokeMethod(extras.window, &QWidget::close, Qt::QueuedConnection);
        }
    }
    extras.controller.reset();
    subRunningInstance();
    m_exitWhenIdle = true;

    // quit when there are no more windows.
    if (shouldExitNow()) {
        m_status = wasSuccessful ? Succeeded : Failed;
        exit(wasSuccessful ? 0 : 1);
    }
}

void Application::ShowGlobalSettings(class QWidget* parent, QString open_page)
{
    if (!m_globalSettingsProvider) {
        return;
    }
    emit globalSettingsAboutToOpen();
    {
        SettingsObject::Lock lock(APPLICATION->settings());
        PageDialog dlg(m_globalSettingsProvider.get(), open_page, parent);
        connect(&dlg, &PageDialog::applied, this, &Application::globalSettingsApplied);
        dlg.exec();
    }
}

MainWindow* Application::showMainWindow(bool minimized)
{
    if (m_mainWindow) {
        m_mainWindow->setWindowState(m_mainWindow->windowState() & ~Qt::WindowMinimized);
        m_mainWindow->raise();
        m_mainWindow->activateWindow();
    } else {
        // Reserve the window before theme initialization or construction can
        // enter a nested event loop and observe the last MCP disconnect.
        ++m_openWindows;
        m_classicActive = true;
        // Classic closes by hiding the window. Reuse its model connections
        // when another client keeps the host alive between activations.
        if (m_closedMainWindow) {
            m_mainWindow = m_closedMainWindow.data();
            m_closedMainWindow.clear();
            if (minimized) m_mainWindow->showMinimized();
            else m_mainWindow->show();
            m_mainWindow->raise();
            m_mainWindow->activateWindow();
            return m_mainWindow;
        }
        m_openingMainWindow = true;
        if (m_cliOptions.mcp) {
            themeManager()->applyCurrentlySelectedTheme(true);
            m_accounts->fillQueue();
        }
        QElapsedTimer windowTimer;
        windowTimer.start();
        m_mainWindow = new MainWindow();
        if (StartupDiagnostics::enabled()) {
            qInfo() << "[Startup] Main window construction ms" << windowTimer.elapsed();
        }
        logStartupMemory("after main window construction");
        if (m_cliOptions.mcp) QTimer::singleShot(0, this, &Application::loadBundledFonts);
        m_openingMainWindow = false;
        replayClassicMessages();
        if (APPLICATION->settings()->get("UseNewUI").toBool()) {
            m_mainWindow->restoreState(QByteArray::fromBase64(APPLICATION->settings()->get("MainWindowState").toString().toUtf8()));
        }
        m_mainWindow->restoreGeometry(QByteArray::fromBase64(APPLICATION->settings()->get("MainWindowGeometry").toString().toUtf8()));

        if (minimized) {
            m_mainWindow->showMinimized();
        } else {
            m_mainWindow->show();
        }

        logStartupMemory("after main window shown");
        m_mainWindow->checkInstancePathForProblems();
        connect(this, &Application::updateAllowedChanged, m_mainWindow, &MainWindow::updatesAllowedChanged);
        connect(m_mainWindow, &MainWindow::isClosing, this, &Application::on_windowClose);
    }
    return m_mainWindow;
}

ViewLogWindow* Application::showLogWindow()
{
    if (m_viewLogWindow) {
        m_viewLogWindow->setWindowState(m_viewLogWindow->windowState() & ~Qt::WindowMinimized);
        m_viewLogWindow->raise();
        m_viewLogWindow->activateWindow();
    } else {
        m_viewLogWindow = new ViewLogWindow();
        connect(m_viewLogWindow, &ViewLogWindow::isClosing, this, &Application::on_windowClose);
        m_openWindows++;
    }
    return m_viewLogWindow;
}

InstanceWindow* Application::showInstanceWindow(BaseInstance* instance, QString page)
{
    if (!instance)
        return nullptr;
    auto id = instance->id();
    QMutexLocker locker(&m_instanceExtrasMutex);
    auto& extras = m_instanceExtras[id];
    auto& window = extras.window;

    if (window) {
// If the window is minimized on macOS or Windows, activate and bring it up
#ifdef Q_OS_MACOS
        if (window->isMinimized()) {
            window->setWindowState(window->windowState() & ~Qt::WindowMinimized);
        }
#elif defined(Q_OS_WIN)
        if (window->isMinimized()) {
            window->showNormal();
        }
#endif

        window->raise();
        window->activateWindow();
    } else {
        window = new InstanceWindow(instance);
        m_openWindows++;
        connect(window, &InstanceWindow::isClosing, this, &Application::on_windowClose);
    }

    if (!page.isEmpty()) {
        window->selectPage(page);
    }
    if (extras.controller) {
        extras.controller->setParentWidget(window);
    }
    return window;
}

void Application::on_windowClose()
{
    m_openWindows--;
    qDebug() << "Application::on_windowClose - openWindows:" << m_openWindows << "runningInstances:" << m_runningInstances;

    auto instWindow = qobject_cast<InstanceWindow*>(sender());
    if (instWindow) {
        QMutexLocker locker(&m_instanceExtrasMutex);
        auto& extras = m_instanceExtras[instWindow->instanceId()];
        extras.window = nullptr;
        if (extras.controller) {
            extras.controller->setParentWidget(m_mainWindow);
        }
    }
    auto mainWindow = qobject_cast<MainWindow*>(sender());
    if (mainWindow) {
        m_closedMainWindow = mainWindow;
        m_classicActive = false;
        m_mainWindow = nullptr;
    }
    auto logWindow = qobject_cast<ViewLogWindow*>(sender());
    if (logWindow) {
        m_viewLogWindow = nullptr;
    }
    m_exitWhenIdle = true;
    // quit when there are no more windows.
    qDebug() << "Application::on_windowClose - shouldExitNow:" << shouldExitNow();
    if (shouldExitNow()) {
        qDebug() << "Application::on_windowClose - Calling exit(0)";
        exit(0);
    }
}

void Application::updateProxySettings(QString proxyTypeStr, QString addr, int port, QString user, QString password)
{
    QNetworkProxyFactory::setUseSystemConfiguration(proxyTypeStr == "Default");
    // Set the application proxy settings.
    if (proxyTypeStr == "SOCKS5") {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, addr, port, user, password));
    } else if (proxyTypeStr == "HTTP") {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, addr, port, user, password));
    } else if (proxyTypeStr == "None") {
        // If we have no proxy set, set no proxy and return.
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    } else {
        // If we have "Default" selected, set Qt to use the system proxy settings.
        QNetworkProxyFactory::setUseSystemConfiguration(true);
    }

    qDebug() << "Detecting proxy settings...";
    QNetworkProxy proxy = QNetworkProxy::applicationProxy();
    m_network->setProxy(proxy);
    LunaDownloadLibrary::instance().setProxy(proxyTypeStr, addr, port, user, password);

    QString proxyDesc;
    if (proxy.type() == QNetworkProxy::NoProxy) {
        qDebug() << "Using no proxy is an option!";
        return;
    }
    switch (proxy.type()) {
        case QNetworkProxy::DefaultProxy:
            proxyDesc = "Default proxy: ";
            break;
        case QNetworkProxy::Socks5Proxy:
            proxyDesc = "Socks5 proxy: ";
            break;
        case QNetworkProxy::HttpProxy:
            proxyDesc = "HTTP proxy: ";
            break;
        case QNetworkProxy::HttpCachingProxy:
            proxyDesc = "HTTP caching: ";
            break;
        case QNetworkProxy::FtpCachingProxy:
            proxyDesc = "FTP caching: ";
            break;
        default:
            proxyDesc = "DERP proxy: ";
            break;
    }
    proxyDesc += QString("%1:%2").arg(proxy.hostName()).arg(proxy.port());
    qDebug() << proxyDesc;
}

HttpMetaCache* Application::metacache()
{
    return m_metacache.get();
}

shared_qobject_ptr<QNetworkAccessManager> Application::network()
{
    return shared_qobject_ptr<QNetworkAccessManager>(QSharedPointer<QNetworkAccessManager>(m_network.get(), [](QNetworkAccessManager*) {}));
}

Meta::Index* Application::metadataIndex()
{
    if (!m_metadataIndex) {
        m_metadataIndex.reset(new Meta::Index());
    }
    return m_metadataIndex.get();
}

void Application::updateCapabilities()
{
    m_capabilities = None;
    if (!getMSAClientID().isEmpty())
        m_capabilities |= SupportsMSA;
    if (!getFlameAPIKey().isEmpty())
        m_capabilities |= SupportsFlame;

#ifdef WITH_GAMEMODE
    if (gamemode_query_status() >= 0)
        m_capabilities |= SupportsGameMode;
#endif

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (!LibraryUtils::findMangoHud().isEmpty())
        m_capabilities |= SupportsMangoHud;
#endif
}

void Application::detectLibraries()
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    m_detectedGLFWPath = LibraryUtils::find(BuildConfig.GLFW_LIBRARY_NAME);
    m_detectedOpenALPath = LibraryUtils::find(BuildConfig.OPENAL_LIBRARY_NAME);
    m_detectedSDLPath = LibraryUtils::find(BuildConfig.SDL_LIBRARY_NAME);
    qDebug() << "Detected native libraries:" << m_detectedGLFWPath << m_detectedOpenALPath << m_detectedSDLPath;
#endif
}

QString Application::getJarPath(QString jarFile)
{
    QStringList potentialPaths = {
#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD)
        FS::PathCombine(m_rootPath, "share", BuildConfig.LAUNCHER_NAME),
#endif
        FS::PathCombine(m_rootPath, "jars"), FS::PathCombine(applicationDirPath(), "jars"),
        // Build-tree layouts used by CMake and Meson.
        FS::PathCombine(applicationDirPath(), "..", "jars"),
        FS::PathCombine(applicationDirPath(), "..", "libraries")
    };
    for (QString p : potentialPaths) {
        QString jarPath = FS::PathCombine(p, jarFile);
        if (QFileInfo(jarPath).isFile())
            return jarPath;
    }
    return {};
}

QString Application::getMSAClientID()
{
    QString clientIDOverride = m_settings->get("MSAClientIDOverride").toString();
    if (!clientIDOverride.isEmpty()) {
        return clientIDOverride;
    }

    return BuildConfig.MSA_CLIENT_ID;
}

QString Application::getFlameAPIKey()
{
    QString keyOverride = m_settings->get("FlameKeyOverride").toString();
    if (!keyOverride.isEmpty()) {
        return keyOverride;
    }

    return BuildConfig.FLAME_API_KEY;
}

QString Application::getModrinthAPIToken()
{
    QString tokenOverride = m_settings->get("ModrinthToken").toString();
    if (!tokenOverride.isEmpty())
        return tokenOverride;

    return QString();
}

QString Application::getUserAgent()
{
    QString uaOverride = m_settings->get("UserAgentOverride").toString();
    if (!uaOverride.isEmpty()) {
        return uaOverride.replace("$LAUNCHER_VER", BuildConfig.printableVersionString());
    }

    return BuildConfig.USER_AGENT;
}

int Application::importPrismSettings(QString* errorMessage)
{
    const QString prismData =
        FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), "../../PrismLauncher");
    const QString configPath = FS::PathCombine(prismData, "prismlauncher.cfg");

    if (!QFileInfo::exists(configPath)) {
        if (errorMessage) {
            *errorMessage = tr("No Prism Launcher settings file was found at %1.").arg(QDir::toNativeSeparators(configPath));
        }
        return -1;
    }

    INIFile source;
    if (!source.loadFile(configPath)) {
        if (errorMessage) {
            *errorMessage = tr("The Prism Launcher settings file could not be read: %1")
                                .arg(QDir::toNativeSeparators(configPath));
        }
        return -1;
    }

    return m_settings->importSettings(source);
}

bool Application::handleDataMigration(const QString& currentData,
                                      const QString& oldData,
                                      const QString& name,
                                      const QString& configFile)
{
    // A sidecar must never wait for an invisible migration dialog. Keep the old
    // profile intact; the existing GUI can offer migration on its next launch.
    if (isHeadless())
        return false;

    QString nomigratePath = FS::PathCombine(currentData, name + "_nomigrate.txt");
    QStringList configPaths = { FS::PathCombine(oldData, configFile), FS::PathCombine(oldData, BuildConfig.LAUNCHER_CONFIGFILE) };

    QLocale locale;

    // Is there a valid config at the old location?
    bool configExists = false;
    for (QString configPath : configPaths) {
        configExists |= QFileInfo::exists(configPath);
    }

    if (!configExists || QFileInfo::exists(nomigratePath)) {
        qDebug() << "<> No migration needed from" << name;
        return false;
    }

    QString message;
    bool currentExists = QFileInfo::exists(FS::PathCombine(currentData, BuildConfig.LAUNCHER_CONFIGFILE));

    if (currentExists) {
        message = tr("Old data from %1 was found, but you already have existing data for %2. Sadly you will need to migrate yourself. Do "
                     "you want to be reminded of the pending data migration next time you start %2?")
                      .arg(name, BuildConfig.LAUNCHER_DISPLAYNAME);
    } else {
        message = tr("It looks like you used %1 before. Do you want to migrate your data to the new location of %2?")
                      .arg(name, BuildConfig.LAUNCHER_DISPLAYNAME);

        QFileInfo logInfo(FS::PathCombine(oldData, name + "-0.log"));
        if (logInfo.exists()) {
            QString lastModified = logInfo.lastModified().toString(locale.dateFormat());
            message = tr("It looks like you used %1 on %2 before. Do you want to migrate your data to the new location of %3?")
                          .arg(name, lastModified, BuildConfig.LAUNCHER_DISPLAYNAME);
        }
    }

    QMessageBox::StandardButton askMoveDialogue =
        QMessageBox::question(nullptr, BuildConfig.LAUNCHER_DISPLAYNAME, message, QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

    auto setDoNotMigrate = [&nomigratePath] {
        QFile file(nomigratePath);
        if (!file.open(QIODevice::WriteOnly)) {
            qWarning() << "setDoNotMigrate failed; Failed to open file" << file.fileName() << "for writing:" << file.errorString();
        }
    };

    // create no-migrate file if user doesn't want to migrate
    if (askMoveDialogue != QMessageBox::Yes) {
        qDebug() << "<> Migration declined for" << name;
        setDoNotMigrate();
        return currentExists;  // cancel further migrations, if we already have a data directory
    }

    if (!currentExists) {
        // Migrate!
        using namespace Filters;

        QList<Filter> filters;
        filters.append(equals(configFile));
        filters.append(equals(BuildConfig.LAUNCHER_CONFIGFILE));  // it's possible that we already used that directory before
        filters.append(startsWith("logs/"));
        filters.append(equals("accounts.json"));
        filters.append(startsWith("accounts/"));
        filters.append(startsWith("assets/"));
        filters.append(startsWith("icons/"));
        filters.append(startsWith("instances/"));
        filters.append(startsWith("libraries/"));
        filters.append(startsWith("mods/"));
        filters.append(startsWith("themes/"));

        ProgressDialog diag;
        diag.showSkipButton(tr("Cancel and exit"));
        DataMigrationTask task(oldData, currentData, any(std::move(filters)), configFile, BuildConfig.LAUNCHER_CONFIGFILE);
        diag.execWithTask(&task);
        if (task.wasSuccessful()) {
            qDebug() << "<> Migration succeeded";
            setDoNotMigrate();
        } else if (task.getState() == Task::State::AbortedByUser) {
            m_status = Application::Succeeded;
        } else {
            QMessageBox::critical(nullptr, BuildConfig.LAUNCHER_DISPLAYNAME,
                                  tr("Migration failed! Reason: %1").arg(task.failReason()));
            m_status = Application::Failed;
        }
    } else {
        qWarning() << "<> Migration was skipped, due to existing data";
    }
    return true;
}

QString Application::defaultDataPath() const
{
    QDir dir;
    if (DesktopServices::isSnap())
        dir = QDir(qEnvironmentVariable("SNAP_USER_COMMON"));
    else
        dir = QDir(FS::PathCombine(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation), ".."));
    return dir.absolutePath();
}

QString Application::portableDataPath() const
{
    return FS::PathCombine(m_rootPath, "UserData");
}

QString Application::dataPathForMode(bool portable) const
{
    return portable ? portableDataPath() : defaultDataPath();
}

QJsonObject Application::dataLocationStatus() const
{
    const auto portablePath = portableDataPath();
    const auto systemPath = defaultDataPath();
    return { { "current", m_dataPath },
             { "portable", m_portable },
             { "portablePath", portablePath },
             { "systemPath", systemPath },
             { "target", dataPathForMode(!m_portable) },
             { "instanceStores", instanceStoresStatus() },
             { "restartRequired", true } };
}

QJsonArray Application::instanceStoresStatus() const
{
    QJsonArray result;
    if (!m_instanceStores)
        return result;
    for (const auto& store : m_instanceStores->stores()) {
        const bool exists = QFileInfo(store.path).isDir();
        auto status = LauncherApiModel::storeStatusFields(store, exists);
        if (!exists) {
            status.insert(QStringLiteral("instanceCount"), -1);
            status.insert(QStringLiteral("scanState"), QStringLiteral("missing"));
        } else if (!store.enabled) {
            status.insert(QStringLiteral("instanceCount"), -1);
            status.insert(QStringLiteral("scanState"), QStringLiteral("disabled"));
        } else if (store.isVanillaCompatible()) {
            QJsonArray foreignInstances;
            for (const auto& instance : VanillaCompatibleProvider::scan(store.id, store.path)) {
                foreignInstances.append(QJsonObject{ { "id", instance.stableId },
                                                     { "name", instance.name },
                                                     { "root", instance.root },
                                                     { "dialect", instance.dialect },
                                                     { "provenance", instance.provenance.toJson() },
                                                     { "versionId", instance.versionId },
                                                     { "gameRoot", instance.layout.gameRoot },
                                                     { "isolated", instance.layout.isolated },
                                                     { "writable", instance.writable } });
            }
            status.insert(QStringLiteral("instances"), foreignInstances);
            status.insert(QStringLiteral("instanceCount"), foreignInstances.size());
            status.insert(QStringLiteral("scanState"), QStringLiteral("ready"));
        } else {
            int instanceCount = 0;
            QDirIterator iterator(store.path, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDirIterator::NoIteratorFlags);
            while (iterator.hasNext()) {
                const auto instanceRoot = iterator.next();
                if (QFileInfo::exists(QDir(instanceRoot).filePath(QStringLiteral("instance.cfg"))))
                    ++instanceCount;
            }
            status.insert(QStringLiteral("instanceCount"), instanceCount);
            status.insert(QStringLiteral("scanState"), QStringLiteral("ready"));
        }
        result.append(status);
    }
    return result;
}

bool Application::addOrUpdateInstanceStore(const QJsonObject& value, QString* errorMessage)
{
    if (!m_instanceStores) {
        if (errorMessage) *errorMessage = tr("Instance store registry is not initialized.");
        return false;
    }
    InstanceStore store;
    store.id = value.value(QStringLiteral("id")).toString();
    store.name = value.value(QStringLiteral("name")).toString();
    store.path = value.value(QStringLiteral("path")).toString();
    const auto format = value.value(QStringLiteral("format")).toString().trimmed().toLower();
    if (store.path.trimmed().isEmpty()) {
        if (errorMessage) *errorMessage = tr("An instance store path is required.");
        return false;
    }
    if (format == QStringLiteral("vanilla-compatible") || format == QStringLiteral("vanilla"))
        store.format = InstanceStoreFormat::VanillaCompatible;
    else if (format.isEmpty() || format == QStringLiteral("prism"))
        store.format = InstanceStoreFormat::Prism;
    else {
        if (errorMessage) *errorMessage = tr("Unsupported instance store format: %1").arg(format);
        return false;
    }
    store.writable = store.isPrism();
    const auto dataRoot = value.value(QStringLiteral("dataRoot"));
    if (store.isPrism() && !dataRoot.isUndefined()) {
        if (!dataRoot.isString()) {
            if (errorMessage) *errorMessage = tr("The Prism data directory must be a string.");
            return false;
        }
        // An explicit association makes path the instances directory. The registry
        // validates the pair and derives the remaining context fields.
        store.context.dataRoot = dataRoot.toString();
    }
    const auto requestedOrigin = value.value(QStringLiteral("origin")).toString().trimmed().toLower();
    store.origin = requestedOrigin == QStringLiteral("portable-derived") ? InstanceStoreOrigin::PortableDerived : InstanceStoreOrigin::User;
    if (store.id.isEmpty()) {
        // addOrUpdate will derive the ID from the canonical path; keep the
        // origin as user for newly added stores.
        store.origin = InstanceStoreOrigin::User;
    } else if (const auto* existing = m_instanceStores->find(store.id)) {
        if (store.isPrism() && existing->isPrism() && dataRoot.isUndefined() &&
            InstanceStoreRegistry::normalizePath(store.path) == existing->canonicalPath)
            store.context.dataRoot = existing->context.dataRoot;
        if (store.format == existing->format)
            store.writable = existing->writable;
        if (!value.contains(QStringLiteral("origin")))
            store.origin = existing->origin;
        if (!value.contains(QStringLiteral("autoEnableWhenPortable")))
            store.autoEnableWhenPortable = existing->autoEnableWhenPortable;
    }
    store.enabled = value.value(QStringLiteral("enabled")).toBool(true);
    store.writable = value.value(QStringLiteral("writable")).toBool(store.writable);
    store.defaultForNewInstances = value.value(QStringLiteral("defaultForNewInstances")).toBool(false);
    if (value.contains(QStringLiteral("autoEnableWhenPortable")))
        store.autoEnableWhenPortable = value.value(QStringLiteral("autoEnableWhenPortable")).toBool(false);
    if (!m_instanceStores->addOrUpdate(std::move(store))) {
        if (errorMessage) *errorMessage = tr("The Prism instance directory is invalid or unavailable.");
        return false;
    }
    m_instanceStores->normalize(m_rootPath, m_portable);
    QString error;
    const auto registryPath = QDir::current().filePath(QStringLiteral("instance-stores.json"));
    if (!m_instanceStores->save(registryPath, &error)) {
        if (errorMessage) *errorMessage = error;
        return false;
    }
    if (m_instances) {
        QStringList prismDirs;
        QList<QPair<QString, QString>> vanillaStores;
        for (const auto& configured : m_instanceStores->stores()) {
            if (!configured.enabled) continue;
            if (configured.isPrism()) prismDirs.append(configured.path);
            else vanillaStores.append({ configured.id, configured.path });
        }
        m_instances->setPrismStores(prismDirs);
        m_instances->setVanillaStores(vanillaStores);
        m_instances->loadList();
    }
    return true;
}

bool Application::removeInstanceStore(const QString& id, QString* errorMessage)
{
    if (!m_instanceStores || id.trimmed().isEmpty()) {
        if (errorMessage) *errorMessage = tr("An instance store ID is required.");
        return false;
    }
    const auto* store = m_instanceStores->find(id);
    if (!store) {
        if (errorMessage) *errorMessage = tr("Instance store not found: %1").arg(id);
        return false;
    }
    if (store->origin == InstanceStoreOrigin::PortableDerived) {
        if (errorMessage) *errorMessage = tr("The portable UserData store is managed automatically and cannot be removed.");
        return false;
    }
    m_instanceStores->remove(id);
    m_instanceStores->normalize(m_rootPath, m_portable);
    QString error;
    if (!m_instanceStores->save(QDir::current().filePath(QStringLiteral("instance-stores.json")), &error)) {
        if (errorMessage) *errorMessage = error;
        return false;
    }
    if (m_instances) {
        QStringList prismDirs;
        QList<QPair<QString, QString>> vanillaStores;
        for (const auto& configured : m_instanceStores->stores()) {
            if (!configured.enabled) continue;
            if (configured.isPrism()) prismDirs.append(configured.path);
            else vanillaStores.append({ configured.id, configured.path });
        }
        m_instances->setPrismStores(prismDirs);
        m_instances->setVanillaStores(vanillaStores);
        m_instances->loadList();
    }
    return true;
}

std::unique_ptr<DataMigrationTask> Application::createDataLocationTask(bool portable, QString* errorMessage) const
{
    if (DesktopServices::isFlatpak()) {
        if (errorMessage) *errorMessage = tr("Flatpak stores launcher data in its application data directory. Add an external instance store to use another folder.");
        return nullptr;
    }
    const auto target = dataPathForMode(portable);
    if (QDir::cleanPath(target) == QDir::cleanPath(m_dataPath)) {
        if (errorMessage) *errorMessage = tr("The launcher is already using this data location.");
        return nullptr;
    }
    if (QFileInfo::exists(FS::PathCombine(target, BuildConfig.LAUNCHER_CONFIGFILE))) {
        if (errorMessage) *errorMessage = tr("The target directory already contains launcher data. Close the launcher and move or back it up before switching.");
        return nullptr;
    }
    if (!FS::ensureFolderPathExists(target)) {
        if (errorMessage) *errorMessage = tr("Could not create the target data directory:\n%1").arg(QDir::toNativeSeparators(target));
        return nullptr;
    }

    using namespace Filters;
    QList<Filter> filters;
    filters.append(equals(BuildConfig.LAUNCHER_CONFIGFILE));
    filters.append(equals("lunalauncher.cfg"));
    filters.append(equals("prismlauncher.cfg"));
    filters.append(equals("accounts.json"));
    filters.append(equals("neo-tasks.json"));
    filters.append(equals("servers.dat"));
    filters.append(equals("lunalauncher_update.cfg"));
    filters.append(startsWith("accounts/"));
    filters.append(startsWith("assets/"));
    filters.append(startsWith("cache/"));
    filters.append(startsWith("icons/"));
    filters.append(startsWith("instances/"));
    filters.append(startsWith("java/"));
    filters.append(startsWith("libraries/"));
    filters.append(startsWith("logs/"));
    filters.append(startsWith("mods/"));
    filters.append(startsWith("resources/"));
    filters.append(startsWith("themes/"));
    filters.append(startsWith("tools/"));
    return std::make_unique<DataMigrationTask>(m_dataPath, target, any(std::move(filters)));
}

bool Application::finishDataLocationSwitch(bool portable, QString* errorMessage)
{
    if (DesktopServices::isFlatpak()) {
        if (errorMessage) *errorMessage = tr("Flatpak stores launcher data in its application data directory. Add an external instance store to use another folder.");
        return false;
    }
    const auto target = dataPathForMode(portable);
    const auto dataMarker = FS::PathCombine(m_rootPath, ".luna-data-dir");
    // An explicit switch in settings replaces the installer's custom location.
    const auto clearCustomLocation = [&]() {
        if (QFileInfo::exists(dataMarker) && !QFile::remove(dataMarker)) {
            if (errorMessage) *errorMessage = tr("Could not remove the custom data-location marker:\n%1").arg(dataMarker);
            return false;
        }
        return true;
    };
    const auto systemMarker = FS::PathCombine(m_rootPath, ".luna-use-system-data");
    if (portable) {
        if (!FS::ensureFolderPathExists(target)) {
            if (errorMessage) *errorMessage = tr("Could not create the portable data directory:\n%1").arg(QDir::toNativeSeparators(target));
            return false;
        }
        if (QFileInfo::exists(systemMarker) && !QFile::remove(systemMarker)) {
            if (errorMessage) *errorMessage = tr("Could not enable portable mode because the system-data marker could not be removed:\n%1").arg(QDir::toNativeSeparators(systemMarker));
            return false;
        }
        // UserData wins over portable.txt. Keep the old marker out of the way
        // so the next start deterministically uses the portable UserData tree.
        const auto marker = FS::PathCombine(m_rootPath, "portable.txt");
        if (QFileInfo::exists(marker)) {
            const auto backup = marker + ".disabled";
            if (QFileInfo::exists(backup) && !QFile::remove(backup)) {
                if (errorMessage) *errorMessage = tr("Could not replace the old portable marker:\n%1").arg(QDir::toNativeSeparators(backup));
                return false;
            }
            if (!FS::move(marker, backup)) {
                if (errorMessage) *errorMessage = tr("Could not disable the old portable marker:\n%1").arg(QDir::toNativeSeparators(marker));
                return false;
            }
        }
        return clearCustomLocation();
    }

    const auto marker = FS::PathCombine(m_rootPath, "portable.txt");
    if (QFileInfo::exists(marker)) {
        const auto backup = marker + ".disabled";
        if (QFileInfo::exists(backup) && !QFile::remove(backup)) {
            if (errorMessage) *errorMessage = tr("Could not replace the old portable marker:\n%1").arg(QDir::toNativeSeparators(backup));
            return false;
        }
        if (!FS::move(marker, backup)) {
            if (errorMessage) *errorMessage = tr("Could not disable the portable marker:\n%1").arg(QDir::toNativeSeparators(marker));
            return false;
        }
    }
    // UserData may still exist and can be the current working directory. Do
    // not rename it while the launcher is running; the marker makes the next
    // start ignore portable detection instead.
    QFile file(systemMarker);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorMessage) *errorMessage = tr("Could not write the data-location marker:\n%1").arg(QDir::toNativeSeparators(systemMarker));
        return false;
    }
    const auto markerContents = QByteArrayLiteral("Use the user data directory; ignore portable UserData.\n");
    if (file.write(markerContents) != markerContents.size() || !file.flush()) {
        if (errorMessage) *errorMessage = tr("Could not write the data-location marker:\n%1").arg(QDir::toNativeSeparators(systemMarker));
        return false;
    }
    return clearCustomLocation();
}

QJsonArray Application::dataMigrationCandidates() const
{
    QJsonArray result;
    const bool currentExists = QFileInfo::exists(FS::PathCombine(m_dataPath, BuildConfig.LAUNCHER_CONFIGFILE));
    for (const auto& candidate : m_pendingDataMigrations) {
        result.append(QJsonObject{ { "name", candidate.name },
                                   { "source", candidate.oldData },
                                   { "configFile", candidate.configFile },
                                   { "target", m_dataPath },
                                   { "currentDataExists", currentExists },
                                   { "canMigrate", true } });
    }
    return result;
}

QJsonObject Application::startupStatus() const
{
    const auto candidates = dataMigrationCandidates();
    const bool setupComplete = m_settings && m_settings->get("NeoUISetupComplete").toBool();
#ifdef Q_OS_ANDROID
    // The Android WebView owns the UI locale and GameActivity provisions Java.
    const bool languageRequired = false;
    const bool javaRequired = false;
#else
    const bool languageRequired = m_settings && m_settings->get("Language").toString().isEmpty();
    const bool javaRequired = m_settings && !(BuildConfig.JAVA_DOWNLOADER_ENABLED && m_settings->get("AutomaticJavaDownload").toBool()) &&
                              !m_settings->get("IgnoreJavaWizard").toBool() &&
                              FS::ResolveExecutable(m_settings->get("JavaPath").toString()).isNull();
#endif
    const bool appearanceRequired = m_settings && [this] {
        const auto theme = m_settings->get("ApplicationTheme").toString();
        const auto icons = m_settings->get("IconTheme").toString();
        if (theme.isEmpty() || icons.isEmpty())
            return true;
        // The wizard defaults use a compiled widget theme and bundled icons.
        // Check the actual icon metadata without scanning custom themes and
        // background packs. Keep full discovery for any other combination.
        if (!m_themeManager && theme == "dark" && icons == "pe_colored" &&
            IconTheme(icons, QStringLiteral(":/icons/pe_colored")).load())
            return false;
        return !themeManager()->isValidApplicationTheme(theme) || !themeManager()->isValidIconTheme(icons);
    }();
    const bool javaQuestionRequired = m_settings && BuildConfig.JAVA_DOWNLOADER_ENABLED && !javaRequired &&
        !m_settings->get("AutomaticJavaDownload").toBool() && !m_settings->get("AutomaticJavaSwitch").toBool() &&
        !m_settings->get("UserAskedAboutAutomaticJavaDownload").toBool();
    const bool pasteRequired = m_settings && !m_settings->get("PastebinURL").toString().isEmpty();
    const bool firstRun = !QFileInfo::exists(FS::PathCombine(m_dataPath, BuildConfig.LAUNCHER_CONFIGFILE));
    return QJsonObject{ { "firstRun", firstRun },
                        { "setupComplete", setupComplete },
                        { "needsSetup", !setupComplete || !candidates.isEmpty() || languageRequired || javaRequired || appearanceRequired ||
                                        javaQuestionRequired || pasteRequired },
                        { "migrationRequired", !candidates.isEmpty() },
                        { "migrations", candidates },
                        { "dataRoot", m_dataPath },
                        { "portable", m_portable },
                        { "headless", isHeadless() },
                        { "languageRequired", languageRequired },
                        { "javaRequired", javaRequired },
                        { "javaQuestionRequired", javaQuestionRequired },
                        { "javaDownloaderEnabled", BuildConfig.JAVA_DOWNLOADER_ENABLED },
                        { "appearanceRequired", appearanceRequired },
                        { "pasteRequired", pasteRequired },
                        { "loginAvailable", m_capabilities.testFlag(Application::SupportsMSA) },
                        { "loginRequired", m_accounts && !m_accounts->anyAccountIsValid() && m_capabilities.testFlag(Application::SupportsMSA) },
                        { "hasAccounts", m_accounts && m_accounts->count() > 0 } };
}

namespace {

bool migrationPathsOverlap(QString first, QString second)
{
#ifdef Q_OS_WIN
    first = first.toCaseFolded();
    second = second.toCaseFolded();
#endif
    const auto contains = [](const QString& parent, const QString& child) {
        return child.startsWith(parent.endsWith('/') ? parent : parent + '/');
    };
    return first == second || contains(first, second) || contains(second, first);
}

QString resolvedMigrationPath(const QFileInfo& path)
{
    if (path.exists())
        return path.canonicalFilePath();
    const auto parent = path.absolutePath();
    if (parent == path.absoluteFilePath())
        return parent;
    return QDir(resolvedMigrationPath(QFileInfo(parent))).filePath(path.fileName());
}

}  // namespace

std::unique_ptr<DataMigrationTask> Application::createDataMigrationTask(const QString& name, const QString& source, QString* errorMessage)
{
    const auto fail = [errorMessage](const QString& message) -> std::unique_ptr<DataMigrationTask> {
        if (errorMessage)
            *errorMessage = message;
        return nullptr;
    };

    auto candidate = std::find_if(m_pendingDataMigrations.cbegin(), m_pendingDataMigrations.cend(),
                                  [&name](const auto& item) { return item.name == name; });
    if (source.isEmpty() && candidate == m_pendingDataMigrations.cend())
        return fail(tr("No pending migration from %1 was found.").arg(name));
    const QFileInfo sourceInfo(source.isEmpty() ? candidate->oldData : QDir::fromNativeSeparators(source));
    if (sourceInfo.isRelative() || !sourceInfo.isDir())
        return fail(tr("Choose an existing launcher data directory."));
    const auto sourceRoot = sourceInfo.canonicalFilePath();
    const QDir sourceDir(sourceRoot);
    const auto targetRoot = QDir(m_dataPath).canonicalPath();
    if (migrationPathsOverlap(sourceRoot, targetRoot))
        return fail(tr("Choose a source directory outside the current Luna data directory."));

    QString configFile;
    if (source.isEmpty()) {
        configFile = candidate->configFile;
        if (!QFileInfo(sourceDir, configFile).isFile())
            configFile = BuildConfig.LAUNCHER_CONFIGFILE;
    } else {
        for (const auto& file : { "prismlauncher.cfg", "polymc.cfg", "multimc.cfg" }) {
            if (QFileInfo(sourceDir, file).isFile()) {
                configFile = QString::fromLatin1(file);
                break;
            }
        }
    }
    if (configFile.isEmpty() || !QFileInfo(sourceDir, configFile).isFile())
        return fail(tr("The selected folder does not contain a Prism Launcher, PolyMC or MultiMC configuration file."));

    INIFile imported;
    if (!imported.loadFile(sourceDir.filePath(configFile)))
        return fail(tr("Could not read the source launcher configuration."));

    QList<DataMigrationTask::CopyLocation> locations;
    if (QFileInfo(sourceDir, "accounts.json").isFile())
        locations.append({ sourceDir.filePath("accounts.json"), QDir(targetRoot).filePath("accounts.json") });
    for (const auto& folder : { "accounts", "assets", "libraries", "resources", "themes" }) {
        if (QFileInfo(sourceDir, folder).isDir())
            locations.append({ sourceDir.filePath(folder), QDir(targetRoot).filePath(folder) });
    }

    for (const auto& key : { "InstanceDir", "CentralModsDir", "IconsDir", "JavaDir", "SkinsDir", "DownloadsDir" }) {
        const auto setting = m_settings->getSetting(key);
        const bool isInstances = setting->id() == "InstanceDir";
        QString path;
        for (const auto& configKey : setting->configKeys()) {
            const auto configured = imported.take(configKey).toString();
            if (path.isEmpty())
                path = configured;
        }
        imported.remove(setting->id() + "Bookmark");
        // The downloads folder can contain arbitrary personal files.
        if (setting->id() == "DownloadsDir")
            continue;
        const auto legacyPath = sourceDir.absoluteFilePath(path.isEmpty() ? setting->defValue().toString() : path);
        if (!QFileInfo(legacyPath).isDir())
            continue;
        const auto configuredTarget = setting->get().toString();
        const auto target = isInstances ? m_instances->instanceDirectories().value(0, configuredTarget) : configuredTarget;
        locations.append({ legacyPath, QDir(targetRoot).absoluteFilePath(target), isInstances });
    }

    for (const auto& location : locations) {
        const auto target = resolvedMigrationPath(QFileInfo(location.target));
        for (const auto& legacy : locations) {
            if (migrationPathsOverlap(QFileInfo(legacy.source).canonicalFilePath(), target))
                return fail(tr("The source and destination folders overlap: %1").arg(QDir::toNativeSeparators(target)));
        }
    }

    // A manual selection may refer to a detected source, including via a junction.
    QString detectedName;
    for (const auto& pending : m_pendingDataMigrations) {
        if (QDir(pending.oldData).canonicalPath() == sourceRoot) {
            detectedName = pending.name;
            break;
        }
    }

    const auto lunaConfig = QDir(targetRoot).filePath(BuildConfig.LAUNCHER_CONFIGFILE);
    imported.remove("NeoUISetupComplete");
    return std::make_unique<DataMigrationTask>(std::move(locations), [this, lunaConfig, imported = std::move(imported), detectedName]() mutable -> QString {
        INIFile current;
        if (QFileInfo::exists(lunaConfig) && !current.loadFile(lunaConfig))
            return tr("Could not read the current Luna configuration.");
        for (const auto& id : m_settings->settingIds()) {
            const auto keys = m_settings->getSetting(id)->configKeys();
            if (std::any_of(keys.cbegin(), keys.cend(), [&current](const auto& key) { return current.contains(key); })) {
                for (const auto& key : keys)
                    imported.remove(key);
            }
        }
        for (auto entry = imported.cbegin(); entry != imported.cend(); ++entry) {
            if (!current.contains(entry.key()))
                current.insert(entry.key(), entry.value());
        }
        if (!current.saveFile(lunaConfig))
            return tr("Could not save the migrated launcher configuration.");

        auto* settings = static_cast<INISettingsObject*>(m_settings.get());
        settings->suspendSave();
        const bool loaded = settings->reload();
        settings->resumeSaveWithoutFlush();
        if (!loaded)
            return tr("Could not load the migrated launcher configuration.");

        m_instances->loadList();
        m_accounts->reloadList();
        m_translations->selectLanguage(m_settings->get("Language").toString());
        themeManager()->refresh();
        themeManager()->applyCurrentlySelectedTheme(true);
        updateCapabilities();

        QString error;
        if (!detectedName.isEmpty())
            declineDataMigration(detectedName, &error);
        return error;
    });
}


bool Application::declineDataMigration(const QString& name, QString* errorMessage)
{
    for (int i = 0; i < m_pendingDataMigrations.size(); ++i) {
        if (m_pendingDataMigrations.at(i).name != name) continue;
        QFile marker(FS::PathCombine(m_dataPath, name + "_nomigrate.txt"));
        if (!marker.open(QIODevice::WriteOnly)) {
            if (errorMessage) *errorMessage = marker.errorString();
            return false;
        }
        marker.close();
        m_pendingDataMigrations.removeAt(i);
        return true;
    }
    if (errorMessage) *errorMessage = tr("No pending migration from %1 was found.").arg(name);
    return false;
}

void Application::triggerUpdateCheck()
{
    if (m_updater) {
        qDebug() << "Checking for updates.";
        m_updater->setBetaAllowed(false);  // There are no other channels than stable
        m_updater->checkForUpdates();
    } else {
        qDebug() << "Updater not available.";
    }
}

QUrl Application::normalizeImportUrl(const QString& url)
{
    auto local_file = QFileInfo(url);
    if (local_file.exists()) {
        return QUrl::fromLocalFile(local_file.absoluteFilePath());
    } else {
        return QUrl::fromUserInput(url);
    }
}

const QString Application::javaPath()
{
    return m_settings->get("JavaDir").toString();
}

void Application::addQSavePath(QString path)
{
    QMutexLocker locker(&m_qsaveResourcesMutex);
    m_qsaveResources[path] = m_qsaveResources.value(path, 0) + 1;
}

void Application::removeQSavePath(QString path)
{
    QMutexLocker locker(&m_qsaveResourcesMutex);
    auto count = m_qsaveResources.value(path, 0) - 1;
    if (count <= 0) {
        m_qsaveResources.remove(path);
    } else {
        m_qsaveResources[path] = count;
    }
}

bool Application::checkQSavePath(QString path)
{
    QMutexLocker locker(&m_qsaveResourcesMutex);
    for (auto partialPath : m_qsaveResources.keys()) {
        if (path.startsWith(partialPath) && m_qsaveResources.value(partialPath, 0) > 0) {
            return true;
        }
    }
    return false;
}
