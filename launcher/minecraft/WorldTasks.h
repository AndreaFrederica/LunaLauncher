#pragma once

#include <QFileInfo>
#include <QFutureWatcher>
#include <QPointer>
#include <QTemporaryDir>
#include <atomic>
#include <memory>

#include "tasks/Task.h"

class WorldList;
namespace ClassicInstanceAccess {
class ModalWrite;
}

class WorldTask : public Task {
   public:
    ~WorldTask() override;
    bool abort() override;
    bool canAbort() const override { return m_phase == Phase::Working; }

   protected:
    enum class Operation { Install, Copy, Rename, Delete };
    WorldTask(WorldList* worlds, QFileInfo source, Operation operation, QString name = {});
    void executeTask() override;

   private:
    enum class Phase { Working, Cancelled, Committing };
    void prepared();
    void validate();
    void publish();
    void finish(QString error = {});
    void complete(const QString& error);

    QPointer<WorldList> m_worlds;
    QFileInfo m_source;
    Operation m_operation;
    QString m_name;
    QString m_root;
    QString m_instanceId;
    std::shared_ptr<ClassicInstanceAccess::ModalWrite> m_access;
    std::atomic<Phase> m_phase{ Phase::Working };
    std::unique_ptr<QTemporaryDir> m_stage;
    std::unique_ptr<Task> m_extract;
    QFutureWatcher<QString> m_worker;
    QString m_offset;
    QString m_incoming;
};

class InstallWorldTask final : public WorldTask {
   public:
    InstallWorldTask(WorldList* worlds, const QFileInfo& source) : WorldTask(worlds, source, Operation::Install) {}
};

class CopyWorldTask final : public WorldTask {
   public:
    CopyWorldTask(WorldList* worlds, const QFileInfo& source, const QString& name) : WorldTask(worlds, source, Operation::Copy, name) {}
};

class RenameWorldTask final : public WorldTask {
   public:
    RenameWorldTask(WorldList* worlds, const QFileInfo& source, const QString& name) : WorldTask(worlds, source, Operation::Rename, name) {}
};

class DeleteWorldTask final : public WorldTask {
   public:
    DeleteWorldTask(WorldList* worlds, const QFileInfo& source) : WorldTask(worlds, source, Operation::Delete) {}
};
