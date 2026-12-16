#pragma once
#include "archive/ArchiveReader.h"
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace PackMetadata {
constexpr int limit = 16 * 1024 * 1024;

inline QByteArray read(const QString& path, int max = limit)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > max) return {};
    return file.read(max);
}

inline QString filename(QString path)
{
    auto name = QFileInfo(path).completeBaseName().trimmed();
    auto stripped = QString(name).remove(QRegularExpression(R"(\s+\(\d+\)$)")).trimmed();
    return stripped.isEmpty() ? name : stripped;
}

inline QString suggested(QString name, QString version)
{
    name = name.trimmed();
    version = version.trimmed();
    if (name.isEmpty() || version.isEmpty()) return name;
    QRegularExpression suffix(QStringLiteral("(?:^|[\\s_(-])v?%1\\)?$").arg(QRegularExpression::escape(version)),
                              QRegularExpression::CaseInsensitiveOption);
    return name.contains(suffix) ? name : name + " " + version;
}

inline QJsonObject parse(QString file, const QByteArray& data)
{
    auto obj = QJsonDocument::fromJson(data).object();
    const bool mr = file.endsWith("modrinth.index.json");
    QString name = obj["name"].toString().trimmed();
    QString version = obj[mr ? "versionId" : "version"].toString().trimmed();
    QString format = mr ? "modrinth" : "curseforge";
    auto minecraft = obj["minecraft"].toObject();
    auto mc = minecraft["version"].toString();
    auto loader = minecraft["modLoaders"].toArray().at(0).toObject()["id"].toString();
    if (mr) {
        auto deps = obj["dependencies"].toObject();
        mc = deps["minecraft"].toString();
        for (auto key : {"forge", "neoforge", "fabric-loader", "quilt-loader"})
            if (deps.contains(key)) loader = QString(key) + "-" + deps[key].toString();
    } else if (file.endsWith("instance.cfg")) {
        format = "prism";
        name = QRegularExpression("(?m)^name=([^\\r\\n]*)").match(QString::fromUtf8(data)).captured(1).trimmed();
    } else if (obj["manifestType"] != "minecraftModpack") return {};
    return {{"format", format}, {"name", name}, {"version", version}, {"author", obj["author"]},
            {"suggestedName", suggested(name, version)}, {"minecraftVersion", mc}, {"loader", loader}};
}

inline int iconRank(QString path)
{
    path = path.toLower();
    if (path == "icon.png") return 3;
    if (path == "overrides/icon.png" || path == "client-overrides/icon.png") return 2;
    static const QRegularExpression fancy(R"(^(?:(?:overrides|client-overrides|\.minecraft|minecraft)/)?config/fancymenu/minecraftwindow/icons/icon\d+x\d+\.png$)");
    return fancy.match(path).hasMatch() ? 1 : 0;
}

inline int iconScore(const QByteArray& data, int rank)
{
    QBuffer buffer;
    buffer.setData(data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "png");
    auto size = reader.size();
    if (!size.isValid() || size.width() != size.height() || size.width() > 2048 || reader.read().isNull()) return 0;
    return rank * 4096 + size.width();
}

inline QJsonObject inspect(const QString& path)
{
    QJsonObject result;
    QString root;
    int depth = INT_MAX;
    MMCZip::ArchiveReader archive(path);
    archive.parse([&](MMCZip::ArchiveReader::File* file, bool& stop) {
        auto key = QDir::cleanPath(file->filename());
        auto leaf = QFileInfo(key).fileName();
        if (!file->isFile() || file->isEncrypted() || key.count('/') >= depth ||
            (leaf != "manifest.json" && leaf != "modrinth.index.json" && leaf != "instance.cfg")) return true;
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        if (!file->copyTo(buffer, limit)) return true;
        auto metadata = parse(leaf, buffer.data());
        if (!metadata.isEmpty()) {
            result = metadata;
            depth = key.count('/');
            root = key.left(key.size() - leaf.size());
            stop = depth == 0;
        }
        return true;
    });
    if (result["suggestedName"].toString().isEmpty()) result["suggestedName"] = filename(path);
    int best = 0;
    MMCZip::ArchiveReader icons(path);
    icons.parse([&](MMCZip::ArchiveReader::File* file, bool&) {
        auto key = QDir::cleanPath(file->filename());
        if (!key.startsWith(root) || !file->isFile() || file->isEncrypted()) return true;
        int rank = iconRank(key.mid(root.size()));
        if (!rank || rank < best / 4096) return true;
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        if (!file->copyTo(buffer, 4 * 1024 * 1024)) return true;
        int score = iconScore(buffer.data(), rank);
        if (score > best) {
            best = score;
            result["iconSource"] = rank == 1 ? "fancymenu" : "icon.png";
            result["icon"] = "data:image/png;base64," + QString::fromLatin1(buffer.data().toBase64());
        }
        return true;
    });
    return result;
}
}
