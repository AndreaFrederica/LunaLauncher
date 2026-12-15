// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2024 Tayou <git@tayou.org>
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
 */
#include "StartupDiagnostics.h"
#include "ThemeManager.h"
#include "AppearanceService.h"
#include "LauncherResources.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QIcon>
#include <QImageReader>
#include <QElapsedTimer>
#include <QSet>
#include <QStyle>
#include <QStyleFactory>
#include "Exception.h"
#include "FileSystem.h"
#include "ui/themes/BrightTheme.h"
#include "ui/themes/CatPack.h"
#include "ui/themes/CustomTheme.h"
#include "ui/themes/DarkTheme.h"
#include "ui/themes/ModernDarkTheme.h"
#include "ui/themes/SystemTheme.h"

#include "Application.h"
#include "settings/SettingsObject.h"

ThemeManager::ThemeManager()
{
    QElapsedTimer startupTimer;
    startupTimer.start();
    QIcon::setFallbackThemeName(QIcon::themeName());
    QIcon::setThemeSearchPaths(QIcon::themeSearchPaths() << m_iconThemeFolder.path());

    themeDebugLog() << "Determining System Widget Theme...";
    const auto& style = QApplication::style();
    m_defaultStyle = style->objectName();
    themeDebugLog() << "System theme seems to be:" << m_defaultStyle;

    m_defaultPalette = QApplication::palette();

    initializeThemes();
    const auto themesAndIconsMs = startupTimer.restart();
    initializeCatPacks();
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] ThemeManager constructed ms" << startupTimer.elapsed()
                << "themes/icons ms" << themesAndIconsMs
                << "widget themes" << m_themes.size() << "icon themes" << m_icons.size()
                << "background packs" << m_catPacks.size();
    }
}

ThemeManager::~ThemeManager()
{
    stopSettingNewWindowColorsOnMac();
}

/// @brief Adds the Theme to the list of themes
/// @param theme The Theme to add
/// @return Theme ID
QString ThemeManager::addTheme(std::unique_ptr<ITheme> theme)
{
    QString id = theme->id();
    if (m_themes.find(id) == m_themes.end())
        m_themes.emplace(id, std::move(theme));
    else
        themeWarningLog() << "Theme(" << id << ") not added to prevent id duplication";
    return id;
}

/// @brief Gets the Theme from the List via ID
/// @param themeId Theme ID of theme to fetch
/// @return Theme at themeId
ITheme* ThemeManager::getTheme(QString themeId)
{
    auto found = m_themes.find(themeId);
    return found == m_themes.end() ? nullptr : found->second.get();
}

QString ThemeManager::addIconTheme(IconTheme theme)
{
    QString id = theme.id();
    if (m_icons.find(id) == m_icons.end())
        m_icons.emplace(id, std::move(theme));
    else
        themeWarningLog() << "IconTheme(" << id << ") not added to prevent id duplication";
    return id;
}

void ThemeManager::initializeThemes()
{
    QElapsedTimer timer;
    timer.start();
    initializeIcons();
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Icon theme scan ms" << timer.restart() << "loaded" << m_icons.size();
    }
    initializeWidgets();
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Widget theme scan ms" << timer.elapsed() << "loaded" << m_themes.size();
    }
}

void ThemeManager::initializeIcons()
{
    // TODO: icon themes and instance icons do not mesh well together. Rearrange and fix discrepancies!
    // set icon theme search path!
    themeDebugLog() << "<> Initializing Icon Themes";

    for (const QString& id : builtinIcons) {
        IconTheme theme(id, QString(":/icons/%1").arg(id));
        if (!theme.load()) {
            themeWarningLog() << "Couldn't load built-in icon theme" << id;
            continue;
        }

        addIconTheme(std::move(theme));
        themeDebugLog() << "Loaded Built-In Icon Theme" << id;
    }

    if (!m_iconThemeFolder.mkpath("."))
        themeWarningLog() << "Couldn't create icon theme folder";
    themeDebugLog() << "Icon Theme Folder Path:" << m_iconThemeFolder.absolutePath();

    // Collect icon theme folders from both user data directory and launcher install directory
    QList<QDir> iconThemeFolders;
    iconThemeFolders.append(m_iconThemeFolder);

    // Add icon themes from all packaged and development resource roots.
    for (const auto& path : LauncherResources::searchPaths(QStringLiteral("iconthemes"))) {
        QDir installIconDir(path);
        if (installIconDir.exists() && installIconDir.absolutePath() != m_iconThemeFolder.absolutePath())
            iconThemeFolders.append(installIconDir);
    }

    // Load icon themes from all collected folders (user themes take precedence)
    QSet<QString> loadedIconIds;
    for (const QDir& iconFolder : iconThemeFolders) {
        QDirIterator directoryIterator(iconFolder.path(), QDir::Dirs | QDir::NoDotAndDotDot);
        while (directoryIterator.hasNext()) {
            QDir dir(directoryIterator.next());
            QString themeId = dir.dirName();

            // Skip if already loaded from user folder
            if (loadedIconIds.contains(themeId)) {
                continue;
            }

            IconTheme theme(themeId, dir.path());
            if (!theme.load())
                continue;

            addIconTheme(std::move(theme));
            themeDebugLog() << "Loaded Custom Icon Theme from" << dir.path();
            loadedIconIds.insert(themeId);
        }
    }

    // Update icon theme search paths to include both user and install directories
    QStringList searchPaths = QIcon::themeSearchPaths();
    for (const QDir& folder : iconThemeFolders) {
        QString path = folder.absolutePath();
        if (!searchPaths.contains(path)) {
            searchPaths.append(path);
        }
    }
    QIcon::setThemeSearchPaths(searchPaths);

    themeDebugLog() << "<> Icon themes initialized.";
}

void ThemeManager::initializeWidgets()
{
    themeDebugLog() << "<> Initializing Widget Themes";
    themeDebugLog() << "Loading Built-in Theme:" << addTheme(std::make_unique<SystemTheme>(m_defaultStyle, m_defaultPalette, true));
    auto darkThemeId = addTheme(std::make_unique<DarkTheme>());
    themeDebugLog() << "Loading Built-in Theme:" << darkThemeId;
    themeDebugLog() << "Loading Built-in Theme:" << addTheme(std::make_unique<BrightTheme>());
    themeDebugLog() << "Loading Built-in Theme:" << addTheme(std::make_unique<ModernDarkTheme>());

    themeDebugLog() << "<> Initializing System Widget Themes";
    QStringList styles = QStyleFactory::keys();
    for (auto& st : styles) {
#ifdef Q_OS_WINDOWS
        if (QSysInfo::productVersion() != "11" && st == "windows11") {
            continue;
        }
#endif
        themeDebugLog() << "Loading System Theme:" << addTheme(std::make_unique<SystemTheme>(st, m_defaultPalette, false));
    }

    // TODO: need some way to differentiate same name themes in different subdirectories
    //  (maybe smaller grey text next to theme name in dropdown?)

    if (!m_applicationThemeFolder.mkpath("."))
        themeWarningLog() << "Couldn't create theme folder";
    themeDebugLog() << "Theme Folder Path:" << m_applicationThemeFolder.absolutePath();

    // Collect theme folders from both user data directory and launcher install directory
    QList<QDir> themeFolders;
    themeFolders.append(m_applicationThemeFolder);

    // Add themes from all packaged and development resource roots.
    for (const auto& path : LauncherResources::searchPaths(QStringLiteral("themes"))) {
        QDir installThemeDir(path);
        if (installThemeDir.exists() && installThemeDir.absolutePath() != m_applicationThemeFolder.absolutePath())
            themeFolders.append(installThemeDir);
    }

    // Load themes from all collected folders (user themes take precedence)
    QSet<QString> loadedThemeIds;
    for (const QDir& themeFolder : themeFolders) {
        QDirIterator directoryIterator(themeFolder.path(), QDir::Dirs | QDir::NoDotAndDotDot);
        while (directoryIterator.hasNext()) {
            QDir dir(directoryIterator.next());
            QString themeId = dir.dirName();

            // Skip if already loaded from user folder
            if (loadedThemeIds.contains(themeId)) {
                continue;
            }

            QFileInfo themeJson(dir.absoluteFilePath("theme.json"));
            if (themeJson.exists()) {
                // Load "theme.json" based themes
                themeDebugLog() << "Loading JSON Theme from:" << themeJson.absoluteFilePath();
                addTheme(std::make_unique<CustomTheme>(getTheme(darkThemeId), themeJson, true));
                loadedThemeIds.insert(themeId);
            } else {
                // Load pure QSS Themes
                QDirIterator stylesheetFileIterator(dir.absoluteFilePath(""), { "*.qss", "*.css" }, QDir::Files);
                while (stylesheetFileIterator.hasNext()) {
                    QFile customThemeFile(stylesheetFileIterator.next());
                    QFileInfo customThemeFileInfo(customThemeFile);
                    themeDebugLog() << "Loading QSS Theme from:" << customThemeFileInfo.absoluteFilePath();
                    addTheme(std::make_unique<CustomTheme>(getTheme(darkThemeId), customThemeFileInfo, false));
                    loadedThemeIds.insert(themeId);
                    break; // Only load first QSS file per folder
                }
            }
        }
    }

    themeDebugLog() << "<> Widget themes initialized.";
}

#ifndef Q_OS_MACOS
void ThemeManager::setTitlebarColorOnMac(WId, const QColor&) {}
void ThemeManager::setTitlebarColorOfAllWindowsOnMac(const QColor&) {}
void ThemeManager::stopSettingNewWindowColorsOnMac() {}
void ThemeManager::restoreSystemWindowColorsOnMac() {}
#endif

QList<IconTheme*> ThemeManager::getValidIconThemes()
{
    QList<IconTheme*> ret;
    ret.reserve(m_icons.size());
    for (auto&& [id, theme] : m_icons) {
        ret.append(&theme);
    }
    return ret;
}

QList<ITheme*> ThemeManager::getValidApplicationThemes()
{
    QList<ITheme*> ret;
    ret.reserve(m_themes.size());
    for (auto&& [id, theme] : m_themes) {
        ret.append(theme.get());
    }
    return ret;
}

QList<CatPack*> ThemeManager::getValidCatPacks()
{
    QList<CatPack*> ret;
    ret.reserve(m_catPacks.size());
    for (auto&& [id, theme] : m_catPacks) {
        ret.append(theme.get());
    }
    return ret;
}

bool ThemeManager::isValidIconTheme(const QString& id)
{
    return !id.isEmpty() && m_icons.find(id) != m_icons.end();
}

bool ThemeManager::isValidApplicationTheme(const QString& id)
{
    return !id.isEmpty() && m_themes.find(id) != m_themes.end();
}

QDir ThemeManager::getIconThemesFolder()
{
    return m_iconThemeFolder;
}

QDir ThemeManager::getApplicationThemesFolder()
{
    return m_applicationThemeFolder;
}

QDir ThemeManager::getCatPacksFolder()
{
    return m_catPacksFolder;
}

void ThemeManager::setIconTheme(const QString& name)
{
    if (m_icons.find(name) == m_icons.end()) {
        themeWarningLog() << "Tried to set invalid icon theme:" << name;
        return;
    }

    auto path = m_icons.at(name).path();
    if (!path.startsWith(":/")) {
        // Managed versions use immutable directories; give Qt the selected
        // package's real directory name while keeping its stable catalog ID.
        auto paths = QIcon::themeSearchPaths();
        paths.prepend(QFileInfo(path).dir().absolutePath());
        paths.removeDuplicates();
        QIcon::setThemeSearchPaths(paths);
        QIcon::setFallbackThemeName("pe_colored");
        QIcon::setThemeName(QFileInfo(path).fileName());
    } else QIcon::setThemeName(name);
}

void ThemeManager::setApplicationTheme(const QString& name, bool initial)
{
    auto systemPalette = qApp->palette();
    auto themeIter = m_themes.find(name);
    if (themeIter != m_themes.end()) {
        auto& theme = themeIter->second;
        themeDebugLog() << "applying theme" << theme->name();
        theme->apply(initial);
        setTitlebarColorOfAllWindowsOnMac(qApp->palette().window().color());

        // The legacy Classic UI menu still applies a widget theme directly.
        // Keep that path subject to the same immediate layout refresh as the
        // AppearanceService transaction path.
        if (m_appearance)
            m_appearance->refreshWindowLayouts();

        m_logColors = theme->logColorScheme();
    } else {
        themeWarningLog() << "Tried to set invalid theme:" << name;
    }
}

void ThemeManager::applyCurrentlySelectedTheme(bool initial)
{
    if (initial) appearance()->initialize();
    else appearance()->adoptLegacySettings();
}

AppearanceService* ThemeManager::appearance()
{
    if (!m_appearance) m_appearance = std::make_unique<AppearanceService>(this);
    return m_appearance.get();
}

QString ThemeManager::getCatPack(QString catName)
{
    auto selected=APPLICATION->settings()->get("BackgroundCat").toString();
    if (m_appearance && !m_appearance->state().value("effective").toObject().isEmpty()) selected=m_appearance->state().value("effective").toObject().value("background").toString();
    auto catIter = m_catPacks.find(!catName.isEmpty() ? catName : selected);
    if (catIter != m_catPacks.end()) {
        auto& catPack = catIter->second;
        themeDebugLog() << "applying catpack" << catPack->id();
        return catPack->path();
    } else {
        themeWarningLog() << "Tried to get invalid catPack:" << catName;
    }

    return m_catPacks.begin()->second->path();
}

QString ThemeManager::addCatPack(std::unique_ptr<CatPack> catPack)
{
    QString id = catPack->id();
    if (m_catPacks.find(id) == m_catPacks.end())
        m_catPacks.emplace(id, std::move(catPack));
    else
        themeWarningLog() << "CatPack(" << id << ") not added to prevent id duplication";
    return id;
}

void ThemeManager::initializeCatPacks()
{
    QElapsedTimer timer;
    timer.start();
    qsizetype imageFiles = 0;
    qint64 imageBytes = 0;
    QList<std::pair<QString, QString>> defaultCats{ { "kitteh", QObject::tr("Background Cat (from MultiMC)") },
                                                    { "rory", QObject::tr("Rory ID 11 (drawn by Ashtaka)") },
                                                    { "rory-flat", QObject::tr("Rory ID 11 (flat edition, drawn by Ashtaka)") },
                                                    { "teawie", QObject::tr("Teawie (drawn by SympathyTea)") } };
    for (auto [id, name] : defaultCats) {
        addCatPack(std::unique_ptr<CatPack>(new BasicCatPack(id, name)));
    }
    if (!m_catPacksFolder.mkpath("."))
        themeWarningLog() << "Couldn't create catpacks folder";
    themeDebugLog() << "CatPacks Folder Path:" << m_catPacksFolder.absolutePath();

    QStringList supportedImageFormats;
    for (auto format : QImageReader::supportedImageFormats()) {
        supportedImageFormats.append("*." + format);
    }

    // Collect catpack folders from both user data directory and launcher install directory
    QList<QDir> catPackFolders;
    catPackFolders.append(m_catPacksFolder);

    // Add catpacks from all packaged and development resource roots.
    for (const auto& path : LauncherResources::searchPaths(QStringLiteral("catpacks"))) {
        QDir installCatDir(path);
        if (installCatDir.exists() && installCatDir.absolutePath() != m_catPacksFolder.absolutePath())
            catPackFolders.append(installCatDir);
    }

    auto loadFiles = [this, supportedImageFormats, &imageFiles, &imageBytes](QDir dir) {
        // Load image files directly
        QDirIterator ImageFileIterator(dir.absoluteFilePath(""), supportedImageFormats, QDir::Files);
        while (ImageFileIterator.hasNext()) {
            QFile customCatFile(ImageFileIterator.next());
            QFileInfo customCatFileInfo(customCatFile);
            ++imageFiles;
            imageBytes += customCatFileInfo.size();
            themeDebugLog() << "Loading CatPack from:" << customCatFileInfo.absoluteFilePath();
            addCatPack(std::unique_ptr<CatPack>(new FileCatPack(customCatFileInfo)));
        }
    };

    // Load catpacks from all collected folders (user catpacks take precedence)
    QSet<QString> loadedCatIds;
    for (const QDir& catFolder : catPackFolders) {
        loadFiles(catFolder);

        QDirIterator directoryIterator(catFolder.path(), QDir::Dirs | QDir::NoDotAndDotDot);
        while (directoryIterator.hasNext()) {
            QDir dir(directoryIterator.next());
            QString catId = dir.dirName();

            // Skip if already loaded from user folder
            if (loadedCatIds.contains(catId)) {
                continue;
            }

            QFileInfo manifest(dir.absoluteFilePath("catpack.json"));
            if (manifest.isFile()) {
                themeDebugLog() << "Loading background manifest from:" << manifest.absoluteFilePath();
                auto pack = JsonCatPack::create(manifest);
                if (pack) {
                    addCatPack(std::move(*pack));
                    loadedCatIds.insert(catId);
                } else {
                    themeWarningLog() << "Couldn't load catpack json:" << pack.error();
                }
            } else {
                loadFiles(dir);
                loadedCatIds.insert(catId);
            }
        }
    }
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Background scan ms" << timer.elapsed() << "loaded" << m_catPacks.size()
                << "image files" << imageFiles << "image bytes" << imageBytes;
    }
}

void ThemeManager::refresh()
{
    m_themes.clear();
    m_icons.clear();
    m_catPacks.clear();

    initializeThemes();
    initializeCatPacks();
    if (m_appearance) m_appearance->reloadCatalog();
}
