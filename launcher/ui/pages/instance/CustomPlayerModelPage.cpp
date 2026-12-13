/*
 *  Luna Launcher - Minecraft Launcher 
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 */
#include "CustomPlayerModelPage.h"
#include <QInputDialog>
#include <QPersistentModelIndex>
#include <QMessageBox>
#include "ui_ExternalResourcesPage.h"

CustomPlayerModelPage::CustomPlayerModelPage(MinecraftInstance* instance, std::shared_ptr<CustomPlayerModelFolderModel> model, QWidget* parent)
    : ExternalResourcesPage(instance, model.get(), parent), m_model(model)
{
    // Hide actions that are not relevant for CustomPlayerModel
    ui->actionEnableItem->setVisible(false);
    ui->actionDisableItem->setVisible(false);
    ui->actionViewConfigs->setVisible(false);
    ui->actionViewHomepage->setVisible(false);
    
    // Add Rename action
    auto renameAction = new QAction(tr("Rename"), this);
    renameAction->setIcon(QIcon::fromTheme("edit-rename"));
    connect(renameAction, &QAction::triggered, this, &CustomPlayerModelPage::renameItem);
    ui->actionsToolbar->addAction(renameAction);

    m_fileSelectionFilter = "%1 (*.cpm *.cpmproject *.json *.png *.zip);;All files (*.*)";
}

void CustomPlayerModelPage::renameItem()
{
    auto selection = m_filterModel->mapSelectionToSource(ui->treeView->selectionModel()->selection());
    if (selection.indexes().isEmpty()) return;

    const QPersistentModelIndex index = selection.indexes().first();
    const QFileInfo fileInfo = m_model->ResourceFolderModel::at(index.row()).fileinfo();
    
    bool ok;
    const QString oldName = fileInfo.fileName();
    QString newName = QInputDialog::getText(this, tr("Rename"),
                                            tr("New name:"), QLineEdit::Normal,
                                            oldName, &ok);
    if (ok && !newName.isEmpty() && newName != oldName) {
        if (!index.isValid() || m_model->ResourceFolderModel::at(index.row()).fileinfo().absoluteFilePath() != fileInfo.absoluteFilePath()) {
            QMessageBox::warning(this, tr("Rename"), tr("The selection changed. Please select the file again."));
            return;
        }
        if (newName == "." || newName == ".." || newName.contains('/') || newName.contains('\\') || !QDir::isRelativePath(newName)) {
            QMessageBox::warning(this, tr("Rename"), tr("Enter a file name without a path."));
            return;
        }
        QString newPath = fileInfo.dir().filePath(newName);
        
        if (QFile::exists(newPath)) {
            QMessageBox::warning(this, tr("Error"), tr("A file with that name already exists."));
            return;
        }

        if (QFile::rename(fileInfo.absoluteFilePath(), newPath)) {
            m_model->update();
        } else {
            QMessageBox::warning(this, tr("Error"), tr("Failed to rename file."));
        }
    }
}
