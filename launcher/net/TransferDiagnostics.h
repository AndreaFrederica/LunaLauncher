// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>

namespace Net {
// Bounded by internal route codes. No request URLs, paths, headers or payloads.
class TransferDiagnostics {
public:
    static TransferDiagnostics& instance()
    {
        static TransferDiagnostics counters;
        return counters;
    }

    qint64 record(const QString& engine, const QString& route, qint64 files = 1)
    {
        QMutexLocker lock(&mutex);
        return counts[{engine, route}] += files;
    }

    QJsonArray snapshot() const
    {
        QMutexLocker lock(&mutex);
        QJsonArray rows;
        for (auto it = counts.cbegin(); it != counts.cend(); ++it)
            rows.append(QJsonObject{ { "engine", it.key().first }, { "route", it.key().second }, { "count", it.value() } });
        return rows;
    }

private:
    mutable QMutex mutex;
    QMap<QPair<QString, QString>, qint64> counts;
};
} // namespace Net
