#include "InstanceCopyTask.h"
#include <QFile>
#include <QFileInfo>
#include <QtConcurrentRun>
#include <memory>
#include "FileSystem.h"
#include "Filter.h"
#include "NullInstance.h"
#include "settings/INISettingsObject.h"
#include "tasks/Task.h"

InstanceCopyTask::InstanceCopyTask(BaseInstance* origInstance, const InstanceCopyPrefs& prefs)
{
    m_origInstance = origInstance;
    m_keepPlaytime = prefs.isKeepPlaytimeEnabled();
    m_useLinks = prefs.isUseSymLinksEnabled();
    m_linkRecursively = prefs.isLinkRecursivelyEnabled();
    m_useHardLinks = prefs.isLinkRecursivelyEnabled() && prefs.isUseHardLinksEnabled();
    m_copySaves = prefs.isLinkRecursivelyEnabled() && prefs.isDontLinkSavesEnabled() && prefs.isCopySavesEnabled();
    m_useClone = prefs.isUseCloneEnabled();

    QString filters = prefs.getSelectedFiltersAsRegex();
    if (m_useLinks || m_useHardLinks) {
        if (!filters.isEmpty())
            filters += "|";
        filters += "instance.cfg";
    }

    qDebug() << "CopyFilters:" << filters;

    if (!filters.isEmpty()) {
        // Set regex filter:
        // FIXME: get this from the original instance type...
        QRegularExpression regexp(filters, QRegularExpression::CaseInsensitiveOption);
        m_matcher = Filters::regexp(regexp);
    }
}

void InstanceCopyTask::executeTask()
{
    if (!m_origInstance) {
        emitFailed(tr("The source instance no longer exists."));
        return;
    }
    const auto source = m_origInstance->instanceRoot();
    const auto game = m_origInstance->gameRoot();
    setStatus(tr("Copying instance %1").arg(m_origInstance->name()));
    m_copyFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this, source, game] {
        // Queue both resets and increments on the task thread in emission order.
        auto resetProgress = [this](qsizetype total) {
            QMetaObject::invokeMethod(this, [this, total] { setProgress(0, total); }, Qt::QueuedConnection);
        };
        auto advance = [this] { setProgress(m_progress + 1, m_progressTotal); };
        if (m_useClone) {
            FS::clone folderClone(source, m_stagingPath);
            folderClone.matcher(m_matcher);
            folderClone(true);
            resetProgress(folderClone.totalCloned());
            connect(&folderClone, &FS::clone::fileCloned, this, advance);
            return folderClone();
        }
        if (m_useLinks || m_useHardLinks) {
            std::unique_ptr<FS::copy> savesCopy;
            if (m_copySaves) {
                const auto stagingGame = FS::PathCombine(m_stagingPath, QFileInfo(game).fileName());
                savesCopy = std::make_unique<FS::copy>(FS::PathCombine(game, "saves"), FS::PathCombine(stagingGame, "saves"));
                (*savesCopy)(true);
                connect(savesCopy.get(), &FS::copy::fileCopied, this, advance);
            }
            FS::create_link folderLink(source, m_stagingPath);
            const int depth = m_linkRecursively ? -1 : 0;
            folderLink.linkRecursively(true).setMaxDepth(depth).useHardLinks(m_useHardLinks).matcher(m_matcher);
            folderLink(true);
            const auto total = folderLink.totalToLink() + (savesCopy ? savesCopy->totalCopied() : 0);
            resetProgress(total);
            connect(&folderLink, &FS::create_link::fileLinked, this, advance);
            bool linked = folderLink();
#if defined Q_OS_WIN32
            if (!linked && !m_useHardLinks) {
                resetProgress(total);
                linked = folderLink.runPrivilegedAndWait();
            }
#endif
            return linked && (!savesCopy || (*savesCopy)());
        }
        FS::copy folderCopy(source, m_stagingPath);
        folderCopy.matcher(m_matcher);
        folderCopy(true);
        resetProgress(folderCopy.totalCopied());
        connect(&folderCopy, &FS::copy::fileCopied, this, advance);
        return folderCopy();
    });
    connect(&m_copyFutureWatcher, &QFutureWatcher<bool>::finished, this, &InstanceCopyTask::copyFinished);
    m_copyFutureWatcher.setFuture(m_copyFuture);
}

void InstanceCopyTask::copyFinished()
{
    // A cancelled QtConcurrent job can still be using the staging directory.
    if (m_copyFuture.isCanceled()) {
        copyAborted();
        return;
    }
    auto successful = m_copyFuture.result();
    if (!successful || !m_origInstance) {
        emitFailed(tr("Instance folder copy failed."));
        return;
    }

    const auto sourceId = m_origInstance->id();
    const auto sourceGame = m_origInstance->gameRoot();
    auto instanceSettings = std::make_unique<INISettingsObject>(FS::PathCombine(m_stagingPath, "instance.cfg"));

    if (!instanceSettings->resetCopiedIdentity()) {
        emitFailed(tr("Could not write the new instance identity."));
        return;
    }
    auto inst = std::make_unique<NullInstance>(m_globalSettings, std::move(instanceSettings), m_stagingPath);
    inst->setName(name());
    inst->setIconKey(m_instIcon);
    if (!m_keepPlaytime) {
        inst->resetTimePlayed();
    }
    if (m_useLinks) {
        inst->addLinkedInstanceId(sourceId);
        const QFileInfo manifest(FS::PathCombine(inst->gameRoot(), "allowed_symlinks.txt"));
        try {
            QByteArray contents;
            if (manifest.exists()) {
                contents = FS::read(manifest.filePath());
                if (!contents.isEmpty() && !contents.endsWith('\n'))
                    contents.append('\n');
            }
            contents.append(sourceGame.toUtf8()).append('\n');
            if (manifest.isSymLink() && !QFile::remove(manifest.filePath())) {
                emitFailed(tr("Could not unlink %1").arg(manifest.filePath()));
                return;
            }
            FS::write(manifest.filePath(), contents);
        } catch (const FS::FileSystemException& e) {
            emitFailed(tr("Could not update allowed_symlinks.txt: %1").arg(e.cause()));
            return;
        }
    }

    inst.reset();
    emitSucceeded();
}

void InstanceCopyTask::copyAborted()
{
    emitFailed(tr("Instance folder copy has been aborted."));
    return;
}

bool InstanceCopyTask::abort()
{
    if (m_copyFutureWatcher.isRunning()) {
        m_copyFutureWatcher.cancel();
        // NOTE: Here we don't do `emitAborted()` because it will be done when `m_copyFutureWatcher` actually cancels, which may not occur
        // immediately.
        return true;
    }
    return false;
}
