#pragma once

#include <QPointer>
#include <QSet>
#include <memory>
#include <optional>
#include <utility>

#include "settings/SettingsObject.h"
#include "tasks/Task.h"
#include "cli/ScopedUserInteraction.h"

/* Helpers */
enum class InstanceNameChange { ShouldChange, ShouldKeep };
[[nodiscard]] InstanceNameChange askForChangingInstanceName(QWidget* parent, const QString& old_name, const QString& new_name);
enum class ShouldUpdate { Update, SkipUpdating, Cancel };
[[nodiscard]] ShouldUpdate askIfShouldUpdate(QWidget* parent, QString original_version_name);
enum class ShouldDeleteSaves { NotAsked, Yes, No };
[[nodiscard]] ShouldDeleteSaves askIfShouldDeleteSaves(QWidget* parent);

struct InstanceName {
   public:
    InstanceName() = default;
    InstanceName(QString name, QString version) : m_original_name(std::move(name)), m_original_version(std::move(version)) {}

    QString modifiedName() const;
    QString originalName() const;
    QString name() const;
    QString version() const;

    void setName(QString name) { m_modified_name = name; }
    void setName(InstanceName& other);

   protected:
    QString m_original_name;
    QString m_original_version;

    QString m_modified_name;
};

class BaseInstance;

class InstanceTask : public Task, public InstanceName {
    Q_OBJECT
   public:
    InstanceTask();
    ~InstanceTask() override;
    bool abort() override;
    QList<Task*> getSubTasks() const override;

    void setCopyTemplateDir(bool enabled) { m_copyTemplateDir = enabled; }
    bool shouldCopyTemplateDir() const { return m_copyTemplateDir; }
    void applyTemplate();

    void setDownloadGameFiles(bool enabled) { m_downloadGameFiles = enabled; }
    void setSkipDownloadOnAbort(bool skip) { m_skipDownloadOnAbort = skip; }
    bool canSkipGameFiles() const { return m_skipDownloadOnAbort && m_gameFilesTask && m_gameFilesTask->isRunning() && !m_downloadAbortRequested; }
    UserInteraction* installChannel = nullptr;
    std::function<bool()> installCancelled;
    std::function<bool(BaseInstance*)> reserveUpdate;
    std::unique_ptr<ScopedUserInteraction> installScope() const
    {
        return installChannel ? std::make_unique<ScopedUserInteraction>(*installChannel, installCancelled) : nullptr;
    }
    void inheritDownloadOptions(const InstanceTask& parent)
    {
        installChannel = parent.installChannel;
        installCancelled = parent.installCancelled;
        reserveUpdate = parent.reserveUpdate;
        m_downloadGameFiles = parent.m_downloadGameFiles;
        m_skipDownloadOnAbort = parent.m_skipDownloadOnAbort;
    }

    void setParentSettings(SettingsObject* settings) { m_globalSettings = settings; }

    void setStagingPath(const QString& stagingPath) { m_stagingPath = stagingPath; }

    void setIcon(const QString& icon) { m_instIcon = icon; }

    void setGroup(const QString& group) { m_instGroup = group; }
    QString group() const { return m_instGroup; }

    bool shouldConfirmUpdate() const { return m_confirm_update; }
    void setConfirmUpdate(bool confirm) { m_confirm_update = confirm; }

    bool shouldOverride() const { return m_update.has_value(); }
    QString originalInstanceID() const { return m_original_instance_id; }
    BaseInstance* updateTarget() const;
    const QStringList& obsoleteFiles() const { return m_filesToRemove; }
    void publishUpdate() const;
    QString committedInstanceId() const { return m_committedInstanceId; }

   protected:
    void bindUpdate(BaseInstance* instance);
    void adoptUpdate(InstanceTask& child);
    struct Update {
        QPointer<BaseInstance> target;
        QString root;
        QString replacementName;
        // Exact instance-relative save roots, scoped to this bound update and its retries.
        QSet<QString> approvedSaves{};
    };
    std::optional<Update> m_update;
    QStringList m_filesToRemove;

   protected: /* data */
    SettingsObject* m_globalSettings = nullptr;
    QString m_instIcon;
    QString m_instGroup;
    QString m_stagingPath;

    bool m_confirm_update = true;

    QString m_original_instance_id;

    // Keep the staged instance alive until the optional download sequence settles.
    std::unique_ptr<BaseInstance> m_createdInstance;
    Task::Ptr m_gameFilesTask;
    void downloadFiles();

   private:
    friend class InstanceList;
    friend class InstanceStaging;
    QString m_committedInstanceId;
    bool m_copyTemplateDir = false;
    std::optional<bool> m_downloadGameFiles;
    bool m_skipDownloadOnAbort = false;
    bool m_downloadAbortRequested = false;
};
