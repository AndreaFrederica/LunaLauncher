// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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

#include "MetaCacheSink.h"
#include "HttpDate.h"
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include "Application.h"

#include "net/Logging.h"

namespace Net {

/** Maximum time to hold a cache entry
 *  = 1 week in seconds
 */
#define MAX_TIME_TO_EXPIRE 1 * 7 * 24 * 60 * 60

MetaCacheSink::MetaCacheSink(MetaEntryPtr entry, ChecksumValidator* md5sum, bool is_eternal)
    : Net::FileSink(entry->getFullPath()), m_entry(entry), m_md5Node(md5sum), m_is_eternal(is_eternal)
{
    addValidator(md5sum);
}

Sink::InitResult MetaCacheSink::initCache(QNetworkRequest& request)
{
    if (!m_entry->isStale()) {
        return InitType::CacheHit;
    }

    // check if file exists, if it does, use its information for the request
    QFile current(m_filename);
    if (current.exists() && current.size() != 0) {
        if (m_entry->getRemoteChangedTimestamp().size()) {
            request.setRawHeader(QString("If-Modified-Since").toLatin1(), m_entry->getRemoteChangedTimestamp().toLatin1());
        }
        if (m_entry->getETag().size()) {
            request.setRawHeader(QString("If-None-Match").toLatin1(), m_entry->getETag().toLatin1());
        }
    }

    return InitType::Ok;
}

Result<> MetaCacheSink::finalizeCache(QNetworkReply& reply)
{
    QFileInfo output_file_info(m_filename);

    const bool unchanged = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 304;
    if (!output_file_info.isFile())
        return std::unexpected(QStringLiteral("Missing cache file: %1").arg(m_filename));
    if (!unchanged)
        m_entry->setMD5Sum(QString::fromLatin1(m_md5Node->hash().toHex()));
    if (!unchanged || reply.hasRawHeader("ETag"))
        m_entry->setETag(QString::fromLatin1(reply.rawHeader("ETag")));
    if (!unchanged || reply.hasRawHeader("Last-Modified"))
        m_entry->setRemoteChangedTimestamp(QString::fromLatin1(reply.rawHeader("Last-Modified")));

    m_entry->setLocalChangedTimestamp(output_file_info.lastModified().toUTC().toMSecsSinceEpoch());

    {  // Cache lifetime
        if (m_is_eternal) {
            qCDebug(taskMetaCacheLogC) << "Adding eternal cache entry:" << m_entry->getFullPath();
            m_entry->makeEternal(true);
        } else if (reply.hasRawHeader("Cache-Control")) {
            auto cache_control_header = reply.rawHeader("Cache-Control");
            qCDebug(taskMetaCacheLogC) << "Parsing 'Cache-Control' header with" << cache_control_header;

            static const QRegularExpression maxAge(R"re((?:^|,)\s*max-age\s*=\s*"?([0-9]+)"?\s*(?:,|$))re",
                                                   QRegularExpression::CaseInsensitiveOption);
            static const QRegularExpression revalidate(R"((?:^|,)\s*(?:no-cache|no-store)\s*(?:,|=|$))",
                                                       QRegularExpression::CaseInsensitiveOption);
            const auto directives = QString::fromLatin1(cache_control_header);
            m_entry->setMaximumAge(revalidate.match(directives).hasMatch() ? 0 : maxAge.match(directives).captured(1).toLongLong());

        } else if (reply.hasRawHeader("Expires")) {
            auto expires_header = reply.rawHeader("Expires");
            qCDebug(taskMetaCacheLogC) << "Parsing 'Expires' header with" << expires_header;

            const auto expires = parseHttpDate(expires_header);
            const auto date = parseHttpDate(reply.rawHeader("Date"));
            const auto origin = date.isValid() ? date : QDateTime::currentDateTimeUtc();
            m_entry->setMaximumAge(expires.isValid() ? qMax<qint64>(0, origin.secsTo(expires)) : 0);
        } else if (!unchanged) {
            m_entry->setMaximumAge(MAX_TIME_TO_EXPIRE);
        }

        if (reply.hasRawHeader("Age")) {
            auto age_header = reply.rawHeader("Age");
            qCDebug(taskMetaCacheLogC) << "Parsing 'Age' header with" << age_header;

            qint64 current_age = age_header.toLongLong();
            m_entry->setCurrentAge(qMax<qint64>(0, current_age));
        } else {
            m_entry->setCurrentAge(0);
        }
    }

    m_entry->setLastRefresh(QDateTime::currentSecsSinceEpoch());
    m_entry->setStale(false);
    APPLICATION->metacache()->updateEntry(m_entry);

    return {};
}

bool MetaCacheSink::hasLocalData()
{
    QFileInfo info(m_filename);
    return info.exists() && info.size() != 0;
}
}  // namespace Net
