#include "InstanceTask.h"
#include "cli/ScopedUserInteraction.h"
#include <QJsonArray>
#include <QFileInfo>

#include "Application.h"
#include "InstanceList.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/MinecraftLoadAndCheck.h"
#include "tasks/SequentialTask.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/CustomMessageBox.h"

#include <QPushButton>

InstanceNameChange askForChangingInstanceName(QWidget* parent, const QString& old_name, const QString& new_name)
{
    if (APPLICATION->isHeadless())
        return headlessConfirm(QObject::tr("Change instance name from %1 to %2?").arg(old_name, new_name)) ? InstanceNameChange::ShouldChange : InstanceNameChange::ShouldKeep;
    auto dialog =
        CustomMessageBox::selectable(parent, QObject::tr("Change instance name"),
                                     QObject::tr("The instance's name seems to include the old version. Would you like to update it?\n\n"
                                                 "Old name: %1\n"
                                                 "New name: %2")
                                         .arg(old_name, new_name),
                                     QMessageBox::Question, QMessageBox::No | QMessageBox::Yes);
    auto result = dialog->exec();

    if (result == QMessageBox::Yes)
        return InstanceNameChange::ShouldChange;
    return InstanceNameChange::ShouldKeep;
}

ShouldUpdate askIfShouldUpdate(QWidget* parent, QString original_version_name)
{
    if (APPLICATION->isHeadless()) {
        if (!activeUserInteraction) return ShouldUpdate::Cancel;
        const auto choice = activeUserInteraction->select(QObject::tr("A matching modpack %1 exists. Choose how to import.").arg(original_version_name),
            QJsonArray{ "Cancel", "Update existing instance", "Create separate instance" });
        return !choice || *choice == 0 ? ShouldUpdate::Cancel : *choice == 1 ? ShouldUpdate::Update : ShouldUpdate::SkipUpdating;
    }
    if (APPLICATION->settings()->get("SkipModpackUpdatePrompt").toBool())
        return ShouldUpdate::SkipUpdating;

    auto info = CustomMessageBox::selectable(
        parent, QObject::tr("Similar modpack was found!"),
        QObject::tr(
            "One or more of your instances are from this same modpack%1. Do you want to create a "
            "separate instance, or update the existing one?\n\nNOTE: Make sure you made a backup of your important instance data before "
            "updating, as worlds can be corrupted and some configuration may be lost (due to pack overrides).")
            .arg(original_version_name),
        QMessageBox::Information, QMessageBox::Cancel);
    QAbstractButton* update = info->addButton(QObject::tr("Update existing instance"), QMessageBox::AcceptRole);
    QAbstractButton* skip = info->addButton(QObject::tr("Create new instance"), QMessageBox::ResetRole);

    info->exec();

    if (info->clickedButton() == update)
        return ShouldUpdate::Update;
    if (info->clickedButton() == skip)
        return ShouldUpdate::SkipUpdating;
    return ShouldUpdate::Cancel;
}

QString InstanceName::name() const
{
    if (!m_modified_name.isEmpty())
        return modifiedName();
    if (!m_original_version.isEmpty())
        return QString("%1 %2").arg(m_original_name, m_original_version);

    return m_original_name;
}

QString InstanceName::originalName() const
{
    return m_original_name;
}

QString InstanceName::modifiedName() const
{
    if (!m_modified_name.isEmpty())
        return m_modified_name;
    return m_original_name;
}

QString InstanceName::version() const
{
    return m_original_version;
}

void InstanceName::setName(InstanceName& other)
{
    m_original_name = other.m_original_name;
    m_original_version = other.m_original_version;
    m_modified_name = other.m_modified_name;
}

InstanceTask::InstanceTask() : Task(), InstanceName() {}

ShouldDeleteSaves askIfShouldDeleteSaves(QWidget* parent)
{
    if (APPLICATION->isHeadless())
        return headlessConfirm(QObject::tr("Delete saves installed by the previous pack version?")) ? ShouldDeleteSaves::Yes : ShouldDeleteSaves::No;
    auto dialog = CustomMessageBox::selectable(parent, QObject::tr("Delete Existing Save Files"),
                                               QObject::tr("An earlier version of this mod pack installed save files.\n"
                                                           "Would you like to remove those existing saves as part of this update?"),
                                               QMessageBox::Question, QMessageBox::No | QMessageBox::Yes);
    auto result = dialog->exec();
    return result == QMessageBox::Yes ? ShouldDeleteSaves::Yes : ShouldDeleteSaves::No;
}

InstanceTask::~InstanceTask() = default;

QList<Task*> InstanceTask::getSubTasks() const
{
    return m_gameFilesTask ? QList<Task*>{ m_gameFilesTask.get() } : QList<Task*>{};
}

bool InstanceTask::abort()
{
    if (!m_gameFilesTask)
        return Task::abort();
    if (!canAbort() || !isRunning())
        return false;
    // abort() can complete the sequence synchronously.
    m_downloadAbortRequested = true;
    return m_gameFilesTask->abort();
}

void InstanceTask::downloadFiles()
{
    // Flush the deferred PackProfile save even when downloads are disabled:
    // the staging wrapper can move the directory synchronously on success.
    m_createdInstance->saveNow();
    auto* minecraft = dynamic_cast<MinecraftInstance*>(m_createdInstance.get());
    if (!minecraft || !m_downloadGameFiles.value_or(m_globalSettings->get("DownloadGameFilesDuringInstanceCreation").toBool())) {
        emitSucceeded();
        return;
    }
    const auto updates = minecraft->createUpdateTask();
    if (updates.isEmpty()) {
        emitSucceeded();
        return;
    }

    // During a pack update Skip only cancels optional game downloads.
    if (shouldOverride())
        m_skipDownloadOnAbort = true;
    auto sequence = makeShared<SequentialTask>();
    sequence->addTask(makeShared<MinecraftLoadAndCheck>(minecraft, Net::Mode::Online));
    for (const auto& update : updates)
        sequence->addTask(update);
    m_gameFilesTask = sequence;
    connect(sequence.get(), &Task::finished, this, [this] {
        if (!isRunning())
            return;
        if (m_downloadAbortRequested && !m_skipDownloadOnAbort) {
            emitAborted();
            return;
        }
        if (!m_gameFilesTask->wasSuccessful() && !m_downloadAbortRequested)
            logWarning(tr("Could not download game files: %1").arg(m_gameFilesTask->failReason()));
        m_createdInstance->saveNow();
        emitSucceeded();
    });
    propagateFromOther(sequence.get());
    setAbortButtonText(m_skipDownloadOnAbort ? tr("Skip") : tr("Cancel"));
    setAbortable(true);
    setDetails(tr("Downloading game files"));
    sequence->start();
}

void InstanceTask::applyTemplate()
{
    if (!shouldCopyTemplateDir() || shouldOverride())
        return;
    if (!InstanceList::copyInstanceTemplate(m_globalSettings->get("TemplateDir").toString(), m_stagingPath))
        logWarning(tr("Failed to copy instance template. The instance has still been created, but contains only partial or no template files."));
}

void InstanceTask::bindUpdate(BaseInstance* instance)
{
    m_original_instance_id = instance->id();
    m_update = Update{ instance, QFileInfo(instance->instanceRoot()).canonicalFilePath(), {} };
}

BaseInstance* InstanceTask::updateTarget() const
{
    if (!m_update || !m_update->target || m_update->root.isEmpty())
        return nullptr;
    auto* target = m_update->target.data();
    return QFileInfo(target->instanceRoot()).canonicalFilePath() == m_update->root ? target : nullptr;
}

void InstanceTask::adoptUpdate(InstanceTask& child)
{
    if (!child.shouldOverride())
        return;
    m_update = std::move(child.m_update);
    m_original_instance_id = child.m_original_instance_id;
    m_filesToRemove = std::move(child.m_filesToRemove);
    m_createdInstance = std::move(child.m_createdInstance);
}

void InstanceTask::publishUpdate() const
{
    if (auto* target = updateTarget(); target && m_createdInstance) {
        if (!m_update->replacementName.isEmpty())
            target->setName(m_update->replacementName);
        target->copyManagedPack(*m_createdInstance);
        target->saveNow();
    }
}
