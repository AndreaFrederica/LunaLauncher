// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QCryptographicHash>
#include <cstdint>
#include <QString>
#include <QUuid>

inline QUuid parseMinecraftUuid(QString value)
{
    // Minecraft Services uses 32 hexadecimal digits; QUuid expects separators.
    if (value.size() == 32) {
        value.insert(20, '-');
        value.insert(16, '-');
        value.insert(12, '-');
        value.insert(8, '-');
    }
    return QUuid(value);
}

inline QUuid offlineMinecraftUuid(const QString& username)
{
    auto input = QString("OfflinePlayer:%1").arg(username).toUtf8();

    // basically a reimplementation of Java's UUID#nameUUIDFromBytes
    QByteArray digest = QCryptographicHash::hash(input, QCryptographicHash::Md5);

    auto bOr = [](QByteArray& array, qsizetype index, std::uint8_t value) { array[index] |= value; };
    auto bAnd = [](QByteArray& array, qsizetype index, std::uint8_t value) { array[index] &= value; };
    bAnd(digest, 6, 0x0f);  // clear version
    bOr(digest, 6, 0x30);   // set to version 3
    bAnd(digest, 8, 0x3f);  // clear variant
    bOr(digest, 8, 0x80);   // set to IETF variant

    return QUuid::fromRfc4122(digest);
}
