// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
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
 */

#include "modplatform/import_ftb/PackHelpers.h"

#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QImageReader>
#include <QString>
#include <QVariant>

#include "FileSystem.h"
#include "Json.h"
#include "modplatform/ModIndex.h"

namespace FTBImportAPP {

QIcon loadFTBIcon(const QString& imagePath)
{
    // Map of type byte to image type string
    static const QHash<char, QByteArray> imageTypeMap = { { 0x00, "png" }, { 0x01, "jpg" }, { 0x02, "gif" }, { 0x03, "webp" } };
    QFile file(imagePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return QIcon();
    }
    char type;
    if (!file.getChar(&type)) {
        qDebug() << "Missing FTB image type header at" << imagePath;
        return QIcon();
    }
    if (!imageTypeMap.contains(type)) {
        qDebug().nospace().noquote() << "Don't recognize FTB image type 0x" << QString::number(type, 16);
        return QIcon();
    }

    auto imageType = imageTypeMap[type];
    // Extract actual image data beyond the first byte
    QImageReader reader(&file, imageType);
    auto pixmap = QPixmap::fromImageReader(&reader);
    if (pixmap.isNull()) {
        qDebug() << "The FTB image at" << imagePath << "is not valid";
        return QIcon();
    }
    return QIcon(pixmap);
}

namespace {
Result<QJsonObject> readMetadata(const QFileInfo& info)
{
    const auto path = info.absoluteFilePath();
    if (!info.exists())
        return std::unexpected(QStringLiteral("Missing FTB metadata: %1").arg(path));
    if (!info.isFile())
        return std::unexpected(QStringLiteral("FTB metadata is not a file: %1").arg(path));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(QStringLiteral("Cannot open %1: %2").arg(path, file.errorString()));
    const auto data = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return std::unexpected(QStringLiteral("Cannot read %1: %2").arg(path, file.errorString()));
    return Json::requireObject(data, path);
}

QFileInfo legacyFile(const QString& path)
{
    const QFileInfo nested(FS::PathCombine(path, ".ftbapp", "version.json"));
    const QFileInfo root(FS::PathCombine(path, "version.json"));
    if (nested.isFile() || (nested.exists() && !root.isFile()))
        return nested;
    return root;
}

bool supportedLoader(ModPlatform::ModLoaderType type)
{
    // Keep in sync with the component IDs actually installed by PackInstallTask.
    return type == ModPlatform::NeoForge || type == ModPlatform::Forge || type == ModPlatform::Fabric || type == ModPlatform::Quilt;
}
}  // namespace

Result<Modpack> parseDirectory(const QString& path)
{
    if (path.isEmpty() || !QFileInfo(path).isDir())
        return std::unexpected(QStringLiteral("Not an FTB instance directory: %1").arg(path));

    Modpack modpack{ path };
    TRY_INTO(const auto& root, readMetadata(QFileInfo(FS::PathCombine(path, "instance.json"))))
    TRY_INTO(modpack.uuid, Json::requireIsType<QString>(root, "uuid"))
    TRY_INTO(modpack.id, Json::requireIsType<int>(root, "id"))
    TRY_INTO(modpack.versionId, Json::requireIsType<int>(root, "versionId"))
    TRY_INTO(modpack.name, Json::requireIsType<QString>(root, "name"))
    TRY_INTO(modpack.version, Json::requireIsType<QString>(root, "version"))
    TRY_INTO(modpack.mcVersion, Json::requireIsType<QString>(root, "mcVersion"))
    TRY_INTO(modpack.totalPlayTime, Json::requireIsType<int>(root, "totalPlayTime"))
    modpack.jvmArgs = root["jvmArgs"].toVariant();

    TRY_INTO(const auto& rawLoader, Json::requireIsType<QString>(root, "modLoader"))
    const auto loader = rawLoader.trimmed();
    const auto separator = loader.indexOf('-');
    if (separator > 0) {
        const auto type = ModPlatform::getModLoaderFromString(loader.left(separator).trimmed().toLower());
        const auto version = loader.mid(separator + 1).trimmed();
        if (supportedLoader(type) && !version.isEmpty()) {
            modpack.loaderType = type;
            modpack.loaderVersion = version;
        }
    }
    // A loaderless local instance need not have either legacy file. Never
    // silently turn malformed legacy metadata into a vanilla installation.
    if (!modpack.loaderType && legacyFile(path).exists()) {
        TRY(legacyInstanceParsing(path, &modpack.loaderType, &modpack.loaderVersion))
    }
    if (!modpack.loaderType && !loader.isEmpty())
        return std::unexpected(QStringLiteral("Invalid or unsupported FTB modLoader: %1").arg(loader));

    auto iconFile = QFileInfo(FS::PathCombine(path, "folder.jpg"));
    if (iconFile.exists() && iconFile.isFile()) {
        modpack.icon = QIcon(iconFile.absoluteFilePath());
    } else {  // the logo is a file that the first bit denotes the image tipe followed by the actual image data
        modpack.icon = loadFTBIcon(FS::PathCombine(path, ".ftbapp", "logo"));
    }
    return modpack;
}

Result<> legacyInstanceParsing(const QString& path, std::optional<ModPlatform::ModLoaderType>* loaderType, QString* loaderVersion)
{
    TRY_INTO(const auto& root, readMetadata(legacyFile(path)))
    TRY_INTO(const auto& targets, Json::requireIsType<QJsonArray>(root, "targets", "version.json targets"))
    for (qsizetype i = 0; i < targets.size(); ++i) {
        const auto field = QStringLiteral("version.json targets[%1]").arg(i);
        TRY_INTO(const auto& target, Json::requireIsType<QJsonObject>(targets.at(i), field))
        TRY_INTO(const auto& name, Json::requireIsType<QString>(target, "name", field + ".name"))
        TRY_INTO(const auto& version, Json::requireIsType<QString>(target, "version", field + ".version"))
        const auto type = ModPlatform::getModLoaderFromString(name.trimmed().toLower());
        if (!supportedLoader(type))
            continue;
        if (version.trimmed().isEmpty())
            return std::unexpected(field + ".version is empty");
        *loaderType = type;
        *loaderVersion = version.trimmed();
        break;
    }
    return {};
}
}  // namespace FTBImportAPP
