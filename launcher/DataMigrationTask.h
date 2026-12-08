// SPDX-FileCopyrightText: 2022 Sefa Eyeoglu <contact@scrumplex.net>
//
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "FileSystem.h"
#include "Filter.h"
#include "tasks/Task.h"

#include <QFuture>
#include <QFutureWatcher>

#include <atomic>
#include <functional>
#include <memory>

/*
 * Migrate existing data from other MMC-like launchers.
 */

class DataMigrationTask : public Task {
    Q_OBJECT
   public:
    struct CopyLocation {
        QString source;
        QString target;
        bool instances = false;
    };

    explicit DataMigrationTask(const QString& sourcePath, const QString& targetPath, Filter pathmatcher,
                               QString legacyConfig = {}, QString launcherConfig = {});
    DataMigrationTask(QList<CopyLocation> locations, std::function<QString()> finish);
    ~DataMigrationTask() override;
    bool abort() override;

   protected:
    virtual void executeTask() override;

   private:
    QString copyFiltered();
    QString stageFile(const QString& from, const QString& stagedPath, const QString& destination, QByteArray& buffer) const;
    QString publishStaged(QDir& staged, const QDir& target, const QString& relative, QStringList& published) const;
    QString copyLocations() const;

    enum class CopyState { Copying, Cancelled, Finished };
    std::atomic<CopyState> m_copyState{ CopyState::Finished };
    QString m_source, m_target;
    Filter m_matcher;
    QString m_legacyConfig, m_launcherConfig;
    QList<CopyLocation> m_locations;
    std::function<QString()> m_finish;
    QFutureWatcher<QString> m_watcher;
};
