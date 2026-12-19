// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "Application.h"
#include "settings/SettingsObject.h"
#include "tasks/Task.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSaveFile>

// Immutable downloads only. Never link writable instance files to another instance.
namespace SharedResources {
inline QString location(QString digest)
{
    if (!APPLICATION->settings()->get("SharedResourceLibrary").toBool())
        return {};
    const auto root = APPLICATION->settings()->get("CentralModsDir").toString();
    digest = digest.trimmed().toLower();
    if (root.isEmpty() || (digest.size() != 40 && digest.size() != 64 && digest.size() != 128) ||
        QByteArray::fromHex(digest.toLatin1()).toHex() != digest.toLatin1())
        return {};
    return QDir(root).absoluteFilePath(".luna-shared/" + digest.left(2) + "/" + digest);
}

inline bool verifiedCopy(const QString& source, const QString& target, const QString& key)
{
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly) || !QDir().mkpath(QFileInfo(target).absolutePath()))
        return false;
    QSaveFile output(target);
    if (!output.open(QIODevice::WriteOnly))
        return false;
    const auto hash = QFileInfo(key).fileName();
    QCryptographicHash check(hash.size() == 40 ? QCryptographicHash::Sha1 :
                             hash.size() == 64 ? QCryptographicHash::Sha256 : QCryptographicHash::Sha512);
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    for (;;) {
        auto n = input.read(buffer.data(), buffer.size());
        if (n < 0) return false;
        if (!n) break;
        check.addData(QByteArrayView(buffer.constData(), n));
        if (output.write(buffer.constData(), n) != n) return false;
    }
    return check.result().toHex() == hash.toLatin1() && output.commit();
}

inline QString find(const QString& digest)
{
    const auto key = location(digest);
    if (key.isEmpty()) return {};
    QFile input(key);
    if (!input.open(QIODevice::ReadOnly)) return {};
    const auto hash = QFileInfo(key).fileName();
    QCryptographicHash check(hash.size() == 40 ? QCryptographicHash::Sha1 :
                             hash.size() == 64 ? QCryptographicHash::Sha256 : QCryptographicHash::Sha512);
    return check.addData(&input) && check.result().toHex() == hash.toLatin1() ? key : QString();
}

inline void remember(const QString& source, const QString& digest)
{
    const auto key = location(digest);
    if (!key.isEmpty() && QFileInfo(source).absoluteFilePath() != key)
        verifiedCopy(source, key, key);
}

inline bool restoreOrTrack(Task* request, const QString& path, const QString& digest)
{
    const auto key = location(digest);
    if (key.isEmpty()) return false;
    if (verifiedCopy(key, path, key)) return true;
    QObject::connect(request, &Task::succeeded, request, [path, digest] { remember(path, digest); });
    return false;
}
}
