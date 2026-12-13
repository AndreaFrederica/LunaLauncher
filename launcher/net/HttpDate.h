// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QByteArray>
#include <QDateTime>

namespace Net {
inline QDateTime parseHttpDate(const QByteArray& header)
{
    auto text = QString::fromLatin1(header).trimmed();
    // Qt's RFC 2822 parser expects a numeric offset for HTTP's GMT zone.
    if (text.endsWith(" GMT", Qt::CaseInsensitive))
        text.replace(text.size() - 3, 3, QStringLiteral("+0000"));
    return QDateTime::fromString(text, Qt::RFC2822Date);
}
}  // namespace Net
