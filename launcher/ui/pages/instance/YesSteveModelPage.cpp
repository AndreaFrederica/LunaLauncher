/*
 *  Luna Launcher - Minecraft Launcher 
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 */
#include "YesSteveModelPage.h"
#include <QInputDialog>
#include <QPersistentModelIndex>
#include <QMessageBox>
#include "ui_ExternalResourcesPage.h"

YesSteveModelPage::YesSteveModelPage(MinecraftInstance* instance, std::shared_ptr<YesSteveModelFolderModel> model, QWidget* parent)
    : ExternalResourcesPage(instance, model.get(), parent), m_model(model)
{
    ui->actionViewConfigs->setVisible(false);
    
    // Add Rename action
    auto renameAction = new QAction(tr("Rename"), this);
    renameAction->setIcon(QIcon::fromTheme("edit-rename"));
    connect(renameAction, &QAction::triggered, this, &YesSteveModelPage::renameItem);
    ui->actionsToolbar->addAction(renameAction);

    m_fileSelectionFilter = "%1 (*.zip *.7z *.ysm);;All files (*.*)";
}

void YesSteveModelPage::renameItem()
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
