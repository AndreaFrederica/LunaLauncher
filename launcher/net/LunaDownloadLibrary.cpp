// SPDX-License-Identifier: GPL-3.0-only
/*
 *  LunaLauncher - Minecraft Launcher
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

#include "LunaDownloadLibrary.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstring>

#include "net/Logging.h"

#if defined(LAUNCHER_APPLICATION)
#include "Application.h"
#include "settings/SettingsObject.h"
#endif

LunaDownloadLibrary& LunaDownloadLibrary::instance()
{
    static LunaDownloadLibrary inst;
    return inst;
}

void LunaDownloadBridge::enqueueTaskEvent(int taskId,
                                         int eventType,
                                         qint64 downloaded,
                                         qint64 total,
                                         qint64 speed,
                                         int threads)
{
    bool scheduleFlush = false;
    {
        QMutexLocker lock(&m_eventMutex);
        const TaskEvent event{ taskId, eventType, downloaded, total, speed, threads };
        if (eventType == static_cast<int>(LunaDownloadEvent::Progress)) {
            if (!m_pendingTerminalTaskIds.contains(taskId)) {
                // Only the newest progress sample matters before the event loop
                // gets a chance to process it.
                m_pendingProgressEvents.insert(taskId, event);
            }
        } else if (!m_pendingTerminalTaskIds.contains(taskId)) {
            m_pendingProgressEvents.remove(taskId);
            m_pendingTerminalEvents.append(event);
            m_pendingTerminalTaskIds.insert(taskId);
        }

        if (!m_eventFlushScheduled && (!m_pendingProgressEvents.isEmpty() || !m_pendingTerminalEvents.isEmpty())) {
            m_eventFlushScheduled = true;
            scheduleFlush = true;
        }
    }

    if (scheduleFlush) {
        QMetaObject::invokeMethod(this, [this] { flushTaskEvents(); }, Qt::QueuedConnection);
    }
}

void LunaDownloadBridge::flushTaskEvents()
{
    QHash<int, TaskEvent> progressEvents;
    QVector<TaskEvent> terminalEvents;
    {
        QMutexLocker lock(&m_eventMutex);
        progressEvents.swap(m_pendingProgressEvents);
        terminalEvents.swap(m_pendingTerminalEvents);
        m_pendingTerminalTaskIds.clear();
        m_eventFlushScheduled = false;
    }

    for (const auto& event : progressEvents) {
        emit taskEvent(event.taskId, event.eventType, event.downloaded, event.total, event.speed, event.threads);
    }
    for (const auto& event : terminalEvents) {
        emit taskEvent(event.taskId, event.eventType, event.downloaded, event.total, event.speed, event.threads);
    }
}

LunaDownloadLibrary::~LunaDownloadLibrary()
{
    if (m_loaded && luna_download_shutdown) {
        luna_download_shutdown();
    }
}

template <typename Fn>
bool LunaDownloadLibrary::resolve(Fn& out, const char* name)
{
    out = reinterpret_cast<Fn>(m_lib.resolve(name));
    if (!out) {
        m_loadError = QStringLiteral("Failed to resolve entry point '%1': %2").arg(QString::fromLatin1(name), m_lib.errorString());
        return false;
    }
    return true;
}

bool LunaDownloadLibrary::load()
{
    if (m_loaded)
        return true;

    if (!QCoreApplication::instance()) {
        m_loadError = QStringLiteral("Luna.Download requires a running application");
        return false;
    }

    m_loadError.clear();
#if defined(Q_OS_ANDROID)
    m_lib.setFileName(QStringLiteral("libLuna.Download.so"));
#elif defined(Q_OS_WIN)
    m_lib.setFileName(QCoreApplication::applicationDirPath() + QStringLiteral("/Luna.Download.dll"));
#else
    m_lib.setFileName(QCoreApplication::applicationDirPath() + QStringLiteral("/Luna.Download"));
    if (!m_lib.load())
        m_lib.setFileName(QStringLiteral("Luna.Download"));
#endif
    if (!m_lib.isLoaded() && !m_lib.load()) {
        m_loadError = m_lib.errorString();
        qCWarning(taskDownloadLogC) << "LunaDownloadLibrary: failed to load Luna.Download:" << m_loadError;
        return false;
    }

    // clang-format off
    // Older libraries still support file transfers.
    httpStart = reinterpret_cast<decltype(httpStart)>(m_lib.resolve("luna_http_start"));
    httpRead = reinterpret_cast<decltype(httpRead)>(m_lib.resolve("luna_http_read"));
    httpRelease = reinterpret_cast<decltype(httpRelease)>(m_lib.resolve("luna_http_release"));
    if (!resolve(luna_download_init,                      "luna_download_init"))                      return false;
    if (!resolve(luna_download_shutdown,                  "luna_download_shutdown"))                  return false;
    if (!resolve(luna_download_start_v2,                  "luna_download_start_v2"))                  return false;
    if (!resolve(luna_download_abort,                     "luna_download_abort"))                     return false;
    if (!resolve(luna_download_release,                   "luna_download_release"))                   return false;
    if (!resolve(luna_download_get_state,                 "luna_download_get_state"))                 return false;
    if (!resolve(luna_download_get_progress,              "luna_download_get_progress"))              return false;
    if (!resolve(luna_download_get_progress_detail,       "luna_download_get_progress_detail"))       return false;
    if (!resolve(luna_download_get_speed,                 "luna_download_get_speed"))                 return false;
    if (!resolve(luna_download_get_active_threads,        "luna_download_get_active_threads"))        return false;
    if (!resolve(luna_download_get_error,                 "luna_download_get_error"))                 return false;
    if (!resolve(luna_free_string,                        "luna_free_string"))                        return false;
    if (!resolve(luna_download_set_thread_limit,          "luna_download_set_thread_limit"))          return false;
    if (!resolve(luna_download_set_chunk_limit, "luna_download_set_chunk_limit")) return false;
    if (!resolve(luna_download_set_smart_concurrency,     "luna_download_set_smart_concurrency"))     return false;
    if (!resolve(luna_download_set_speed_limit,           "luna_download_set_speed_limit"))           return false;
    if (!resolve(luna_download_set_proxy,                 "luna_download_set_proxy"))                 return false;
    if (!resolve(luna_download_set_event_callback,        "luna_download_set_event_callback"))        return false;
    // clang-format on

    if (luna_download_init() != 0) {
        m_loadError = QStringLiteral("luna_download_init() failed");
        return false;
    }

    m_bridge = new LunaDownloadBridge;
    luna_download_set_event_callback(reinterpret_cast<void*>(&LunaDownloadLibrary::nativeEventCallback));

#if defined(LAUNCHER_APPLICATION)
    // Apply configured transfer limits.
    if (APPLICATION_DYN) {
        auto s = APPLICATION->settings();
        luna_download_set_thread_limit(s->get("LunaDownloadThreadLimit").toInt());
        luna_download_set_chunk_limit(s->get("LunaDownloadChunkLimit").toInt());
        luna_download_set_smart_concurrency(s->get("LunaDownloadSmartConcurrency").toBool() ? 1 : 0);
        luna_download_set_speed_limit(static_cast<long long>(s->get("LunaDownloadSpeedLimitKBps").toInt()) * 1024);
        const auto proxyType = s->get("ProxyType").toString().toUtf8();
        const auto proxyHost = s->get("ProxyAddr").toString().toUtf8();
        const auto proxyUser = s->get("ProxyUser").toString().toUtf8();
        const auto proxyPassword = s->get("ProxyPass").toString().toUtf8();
        luna_download_set_proxy(proxyType.constData(), proxyHost.constData(), s->get("ProxyPort").toInt(), proxyUser.constData(),
                               proxyPassword.constData());
    }
#endif

    m_loaded = true;
    qCDebug(taskDownloadLogC) << "LunaDownloadLibrary: Luna.Download loaded successfully";
    return true;
}

void LunaDownloadLibrary::nativeEventCallback(int taskId,
                                             int eventType,
                                             long long downloaded,
                                             long long total,
                                             long long speed,
                                             int threads)
{
    // Called on a .NET threadpool thread — marshal to the Qt main thread.
    auto* bridge = instance().m_bridge;
    if (!bridge)
        return;
    bridge->enqueueTaskEvent(taskId, eventType, downloaded, total, speed, threads);
}


int LunaDownloadLibrary::startDownload(const QJsonArray& files)
{
    if (!isLoaded() || files.isEmpty())
        return -1;
    const auto json = QJsonDocument(files).toJson(QJsonDocument::Compact);
    return luna_download_start_v2(json.constData());
}

void LunaDownloadLibrary::abortDownload(int taskId)
{
    if (isLoaded() && taskId >= 0)
        luna_download_abort(taskId);
}

void LunaDownloadLibrary::releaseTask(int taskId)
{
    if (isLoaded() && taskId >= 0)
        luna_download_release(taskId);
}

int LunaDownloadLibrary::taskState(int taskId)
{
    if (!isLoaded() || taskId < 0)
        return -1;
    return luna_download_get_state(taskId);
}

double LunaDownloadLibrary::taskProgress(int taskId)
{
    if (!isLoaded() || taskId < 0)
        return 0.0;
    return luna_download_get_progress(taskId);
}

QByteArray LunaDownloadLibrary::taskProgressDetailJson(int taskId)
{
    if (!isLoaded() || taskId < 0)
        return {};
    const char* ptr = luna_download_get_progress_detail(taskId);
    if (!ptr)
        return {};
    // Deep copy before freeing the native string.
    QByteArray result(ptr, static_cast<qsizetype>(std::strlen(ptr)));
    luna_free_string(ptr);
    return result;
}

QString LunaDownloadLibrary::taskErrorString(int taskId)
{
    if (!isLoaded() || taskId < 0)
        return {};
    const char* ptr = luna_download_get_error(taskId);
    if (!ptr)
        return {};
    QString result = QString::fromUtf8(ptr);
    luna_free_string(ptr);
    return result;
}

qint64 LunaDownloadLibrary::globalSpeed()
{
    return isLoaded() ? static_cast<qint64>(luna_download_get_speed()) : 0;
}

int LunaDownloadLibrary::globalActiveThreads()
{
    return isLoaded() ? luna_download_get_active_threads() : 0;
}

void LunaDownloadLibrary::setThreadLimit(int limit)
{
    if (isLoaded())
        luna_download_set_thread_limit(limit);
}

void LunaDownloadLibrary::setChunkLimit(int limit)
{
    if (isLoaded()) luna_download_set_chunk_limit(limit);
}

void LunaDownloadLibrary::setSmartConcurrency(bool enabled)
{
    if (m_loaded && luna_download_set_smart_concurrency)
        luna_download_set_smart_concurrency(enabled ? 1 : 0);
}

void LunaDownloadLibrary::setSpeedLimit(qint64 bytesPerSec)
{
    if (isLoaded())
        luna_download_set_speed_limit(static_cast<long long>(bytesPerSec));
}

void LunaDownloadLibrary::setProxy(const QString& type,
                                  const QString& host,
                                  int port,
                                  const QString& user,
                                  const QString& password)
{
    if (!isLoaded())
        return;

    const auto typeUtf8 = type.toUtf8();
    const auto hostUtf8 = host.toUtf8();
    const auto userUtf8 = user.toUtf8();
    const auto passwordUtf8 = password.toUtf8();
    luna_download_set_proxy(typeUtf8.constData(), hostUtf8.constData(), port, userUtf8.constData(), passwordUtf8.constData());
}
