// SPDX-License-Identifier: GPL-3.0-only
#include "MinecraftClientRoute.h"

#include "FileSystem.h"
#include <QDir>
#include <QFileInfo>
#include <utility>

MinecraftClientRoute MinecraftClientRoute::external(QString clientJar, QString version, QString loaderType)
{
    MinecraftClientRoute route;
    route.m_clientJar = QDir::cleanPath(std::move(clientJar));
    route.m_version = std::move(version);
    route.m_loaderType = std::move(loaderType).trimmed().toLower();
    return route;
}

QStringList MinecraftClientRoute::applyToClassPath(const QStringList& jars) const
{
    if (m_clientJar.isEmpty() || !QFileInfo::exists(m_clientJar))
        return jars;

    const auto normalizedClientJar = QDir::fromNativeSeparators(QFileInfo(m_clientJar).absoluteFilePath());
    const auto cachedClientName = QStringLiteral("minecraft-%1-client.jar").arg(m_version);
    const auto clientDirectoryMarker = QStringLiteral("/com/mojang/minecraft/");
    const auto pathKey = [](QString path) {
        path = QDir::fromNativeSeparators(QFileInfo(path).absoluteFilePath());
#ifdef Q_OS_WIN
        return path.toLower();
#else
        return path;
#endif
    };
    const auto fileNameKey = [](QString name) {
#ifdef Q_OS_WIN
        return name.toLower();
#else
        return name;
#endif
    };
    const auto normalizedClientKey = pathKey(normalizedClientJar);
    const auto cachedClientNameKey = fileNameKey(cachedClientName);
    const auto clientDirectoryMarkerKey = fileNameKey(clientDirectoryMarker);
    QStringList filtered;
    QStringList filteredKeys;
    for (const auto& jar : jars) {
        const auto normalized = QDir::fromNativeSeparators(QFileInfo(jar).absoluteFilePath());
        const auto fileName = QFileInfo(normalized).fileName();
        const auto normalizedKey = pathKey(normalized);
        const auto isForeignClient = normalizedKey == normalizedClientKey;
        const auto isMojangClient = fileNameKey(normalized).contains(clientDirectoryMarkerKey)
            || fileNameKey(fileName) == cachedClientNameKey
            || fileNameKey(fileName) == fileNameKey(QStringLiteral("minecraft-game-client.jar"));
        if (isMojangClient && !isForeignClient)
            continue;
        if (!filteredKeys.contains(normalizedKey)) {
            filtered.append(jar);
            filteredKeys.append(normalizedKey);
        }
    }

    const auto clientPath = QFileInfo(m_clientJar).absoluteFilePath();
    if (!filteredKeys.contains(normalizedClientKey))
        filtered.append(clientPath);
    return filtered;
}

QString MinecraftClientRoute::includeClientInForgeIgnoreList(const QString& argument, const QString& clientPath)
{
    const QString prefix = QStringLiteral("-DignoreList=");
    if (!argument.startsWith(prefix) || clientPath.isEmpty()) return argument;
    auto entries = argument.mid(prefix.size()).split(',', Qt::SkipEmptyParts);
    const auto addName = [&](const QString& path) {
        const auto name = QFileInfo(path).fileName();
        if (!name.isEmpty() && !name.contains(',') && !entries.contains(name)) entries.append(name);
    };
    addName(clientPath);
#ifdef Q_OS_WIN
    addName(FS::getPathNameInLocal8bit(clientPath));
#endif
    return prefix + entries.join(',');
}

QStringList MinecraftClientRoute::jvmArguments() const
{
    if (m_loaderType == QStringLiteral("forge") || m_loaderType == QStringLiteral("neoforge"))
        return { QStringLiteral("-Dforgewrapper.minecraft=") + QFileInfo(m_clientJar).absoluteFilePath() };
    return {};
}
