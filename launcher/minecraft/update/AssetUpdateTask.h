#pragma once
#include <QFutureWatcher>
#include "net/NetJob.h"
#include "tasks/Task.h"
class MinecraftInstance;
struct AssetsIndex;

enum AssetVerificationMode {
    AlwaysVerify = 0,
    CheckExistence = 1,
    CacheWithExpiry = 2,
    SkipVerification = 3,
};

class AssetUpdateTask : public Task {
    Q_OBJECT
   public:
    AssetUpdateTask(MinecraftInstance* inst, bool forceIntegrityCheck = false);
    ~AssetUpdateTask() override { if (m_seedJob) m_seedJob->cancel(); }

    void executeTask() override;

    bool canAbort() const override;
    QList<Task*> getSubTasks() const override { return downloadJob ? QList<Task*>{ downloadJob.get() } : QList<Task*>{}; }

   public:
    static QString resourceUrl();

   private slots:
    void assetIndexFinished();
    void assetIndexFailed(QString reason);
    void assetsFailed(QString reason);

   public slots:
    bool abort() override;

   private:
    void downloadObjects(AssetsIndex& index);
    QFutureWatcher<void>* m_seedJob = nullptr;
    bool m_seedAborted = false;
    MinecraftInstance* m_inst;
    NetJob::Ptr downloadJob;
    int m_verificationMode = CheckExistence;
    int m_cacheExpiryDays = 7;
    bool m_forceIntegrityCheck = false;
};
