#include "InstanceCreationTask.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>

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

    // A malformed update index is not an instruction to create a new instance.
    if (!m_error_message.isEmpty()) {
        emitFailed(m_error_message);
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
    // Old override inventories are user-editable. Never schedule a directory,
    // a parent traversal or a path through a link for removal on update.
    path = QDir::cleanPath(QDir::fromNativeSeparators(path));
    if (path == "." || path == ".." || path.startsWith("../") || QDir::isAbsolutePath(path) || path.contains(':'))
        return;
    auto current = dir.absolutePath();
    for (const auto& part : path.split('/')) {
        current = QDir(current).filePath(part);
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction()) return;
    }
    if (QFileInfo(current).isDir()) return;
    // This is only a candidate. InstanceStaging asks after both the old
    // inventory and the incoming worlds are known; apply enforces the answer.
    qDebug() << "Scheduling" << path << "for removal";
    m_filesToRemove.append(dir.absoluteFilePath(path));
    if (checkDisabled) {
        // Apply the same checks to the enabled/disabled counterpart as well.
        const auto alternate = path.endsWith(".disabled") ? path.chopped(9) : path + ".disabled";
        if (!alternate.endsWith('/')) scheduleToDelete(parent, dir, alternate, false);
    }
}
