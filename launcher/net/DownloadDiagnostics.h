// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "Application.h"
#include "settings/SettingsObject.h"
#include "Request.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>

namespace Net::DownloadDiagnostics {
inline bool enabled()
{
    return APPLICATION_DYN && APPLICATION->settings() && APPLICATION->settings()->get("DownloadDiagnostics").toBool();
}

// Keep public artifact paths only. Private mirrors may put access keys in path segments.
inline QString address(QUrl url)
{
    if (url.scheme() != "https" && url.scheme() != "http") return {};
    const auto host = url.host();
    static const QRegularExpression artifact("^/data/[a-zA-Z0-9]+/versions/[a-zA-Z0-9]+/[^/]+$");
    bool keep = host == "cdn.modrinth.com" && artifact.match(url.path()).hasMatch();
    if (host == "api.modrinth.com")
        keep = QStringList{"/v2/projects", "/v2/version_files", "/v2/search", "/v2/versions"}.contains(url.path());
    if (!keep) url.setPath("/");
    return url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment | QUrl::FullyEncoded);
}

inline void write(Request* task, const QString& event, QJsonObject data = {})
{
    if (!enabled()) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto start = task->property("diagnosticStart").toLongLong();
    const auto transfer = task->property("transfer").toJsonObject();
    data.insert("time", QDateTime::fromMSecsSinceEpoch(now, Qt::UTC).toString(Qt::ISODateWithMs));
    data.insert("event", event);
    data.insert("id", task->getUid().toString(QUuid::WithoutBraces));
    data.insert("attempt", task->property("diagnosticAttempt").toInt());
    data.insert("engine", transfer.value("engine"));
    data.insert("route", transfer.value("route"));
    data.insert("url", address(task->url()));
    if (start) data.insert("elapsedMs", qMax<qint64>(0, now - start));
    const QString path = "logs/downloads.jsonl";
    if (!QDir().mkpath("logs")) return;
    QFile log(path);
    if (log.size() >= 8 * 1024 * 1024) {
        QFile::remove(path + ".1");
        if (!log.rename(path + ".1")) return;
        log.setFileName(path);
    }
    if (log.open(QIODevice::WriteOnly | QIODevice::Append))
        log.write(QJsonDocument(data).toJson(QJsonDocument::Compact) + '\n');
}

inline void begin(Request* task, const QString& engine)
{
    if (!enabled()) return;
    const int attempt = task->property("diagnosticAttempt").toInt() + 1;
    task->setProperty("diagnosticAttempt", attempt);
    task->setProperty("diagnosticStart", QDateTime::currentMSecsSinceEpoch());
    if (attempt == 1) {
        task->setProperty("diagnosticOriginal", address(task->url()));
        QObject::connect(task, &Task::finished, task, [task] {
            write(task, task->wasSuccessful() ? "success" :
                  task->getState() == Task::State::AbortedByUser ? "cancelled" : "failed");
        });
    }
    const auto s = APPLICATION->settings();
    const bool aria = engine == "aria2" && !s->get("Aria2UseLauncherProxy").toBool();
    const auto mode = s->get(aria ? "Aria2ProxyType" : "ProxyType").toString();
    QJsonObject data{{"original", task->property("diagnosticOriginal").toString()},
                     {"proxyMode", mode}, {"configuredBackend", s->get("DownloadBackend").toInt()},
                     {"gameMirror", s->get("DownloadMirrorType").toInt()},
                     {"modrinthMirror", s->get("ModrinthMirror").toInt()},
                     {"curseForgeMirror", s->get("CurseForgeMirror").toInt()}};
    if (mode == "HTTP" || mode == "SOCKS5") {
        QUrl proxy;
        proxy.setHost(s->get(aria ? "Aria2ProxyAddr" : "ProxyAddr").toString());
        data.insert("proxyHost", proxy.host());
        data.insert("proxyPort", s->get(aria ? "Aria2ProxyPort" : "ProxyPort").toInt());
    }
    QJsonArray sources;
    for (const auto& url : task->downloadUrls()) sources.append(address(url));
    data.insert("sources", sources);
    write(task, "start", data);
}
}
