#include "InstanceCreationTask.h"

#include <QDebug>
#include <QDir>
#include <QFile>

#include "InstanceTask.h"
#include "BaseInstance.h"

bool InstanceCreationTask::abort()
{
    if (!canAbort()) {
        return false;
    }

    if (m_gameFilesTask)
        return InstanceTask::abort();
    m_abort = true;
    return true;
}

void InstanceCreationTask::executeTask()
{
    setAbortable(true);

    if (updateInstance()) {
        emitSucceeded();
        return;
    }

    // When the user aborted in the update stage.
    if (m_abort) {
        emitAborted();
        return;
    }

    m_createdInstance = createInstance();
    if (m_abort) {
        emitAborted();
        return;
    }

    if (!m_createdInstance) {
        qWarning() << "Instance creation failed!";
        if (!m_error_message.isEmpty()) {
            qWarning() << "Reason:" << m_error_message;
            emitFailed(tr("Error while creating new instance:\n%1").arg(m_error_message));
        } else {
            emitFailed(tr("Error while creating new instance."));
        }

        return;
    }

    // The staging wrapper removes obsolete files together with the replacement.
    // No live files should change while downloads and prompts are pending.
    if (m_abort)
        emitAborted();
    else
        downloadFiles();
}

void InstanceCreationTask::scheduleToDelete(QWidget* parent, QDir dir, QString path, bool checkDisabled)
{
    if (path.isEmpty()) {
        return;
    }
    if (path.startsWith("saves/")) {
        if (m_shouldDeleteSaves == ShouldDeleteSaves::NotAsked) {
            m_shouldDeleteSaves = askIfShouldDeleteSaves(parent);
        }
        if (m_shouldDeleteSaves == ShouldDeleteSaves::No) {
            return;
        }
    }
    qDebug() << "Scheduling" << path << "for removal";
    m_filesToRemove.append(dir.absoluteFilePath(path));
    if (checkDisabled) {
        if (path.endsWith(".disabled")) {  // remove it if it was enabled/disabled by user
            m_filesToRemove.append(dir.absoluteFilePath(path.chopped(9)));
        } else {
            m_filesToRemove.append(dir.absoluteFilePath(path + ".disabled"));
        }
    }
}
