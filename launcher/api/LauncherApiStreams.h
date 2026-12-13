// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <memory>

class LauncherApi;
class LaunchTask;
class BaseInstance;

// Per-session subscriptions. Both polling consumers and the native transport
// have independent cursors into the same bounded event history.
class LauncherApiStreams {
   public:
    explicit LauncherApiStreams(LauncherApi& api);
    ~LauncherApiStreams();
    QJsonArray notifications();

   private:
    struct Subscription;
    std::shared_ptr<Subscription> create(const QString& type, BaseInstance* instance = nullptr);
    void append(const std::shared_ptr<Subscription>& sub, QJsonObject event);
    void attachConsole(const std::shared_ptr<Subscription>& sub, LaunchTask* task);
    QJsonObject subscribeConsole(const QJsonObject& p);
    QJsonObject subscribeLifecycle();
    QJsonObject subscribeChanges(const QString& sessionId);
    QJsonObject subscribeMultiplayerLog(const QJsonObject& p);
    QJsonObject subscribeFile(const QJsonObject& p);
    QJsonObject subscribeResources(const QJsonObject& p);
    QJsonObject subscribeMemory(const QJsonObject& p);
    QJsonObject subscribeTasks(const QJsonObject& p, const QString& sessionId);
    QJsonObject poll(const std::shared_ptr<Subscription>& sub, qint64 after, int limit) const;
    QHash<QString, std::shared_ptr<Subscription>> m_subscriptions;
};
