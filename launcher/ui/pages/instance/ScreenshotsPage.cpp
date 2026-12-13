// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2022 TheKodeToad <TheKodeToad@proton.me>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include "ScreenshotsPage.h"
#include "BuildConfig.h"
#include "ui_ScreenshotsPage.h"

#include <QClipboard>
#include <QEvent>
#include <QCache>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QIdentityProxyModel>
#include <QMimeData>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>
#include <utility>
#include <QFileSystemModel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QModelIndex>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QStyledItemDelegate>

#include <Application.h>
#include "settings/SettingsObject.h"

#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/ProgressDialog.h"

#include "net/NetJob.h"
#include "screenshots/ImgurAPI.h"
#include "tasks/SequentialTask.h"

#include <DesktopServices.h>
#include <FileSystem.h>

class ScreenshotsFSModel : public QFileSystemModel {
   public:
    bool canDropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) const override
    {
        const QUrl root = QUrl::fromLocalFile(rootPath());
        // this disables reordering items inside the model
        // by rejecting drops if the file is already inside the folder
        if (data->hasUrls()) {
            for (auto& url : data->urls()) {
                if (root.isParentOf(url)) {
                    return false;
                }
            }
        }
        return QFileSystemModel::canDropMimeData(data, action, row, column, parent);
    }
};

namespace {
QImage loadThumbnail(const QString& path)
{
    const QImage image(path);
    if (image.isNull())
        return {};
    const auto small = image.scaled(512, 512, Qt::KeepAspectRatio).scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage square(256, 256, QImage::Format_ARGB32_Premultiplied);
    square.fill(Qt::transparent);
    QPainter painter(&square);
    painter.drawImage((256 - small.width()) / 2, (256 - small.height()) / 2, small);
    painter.end();
    return square;
}

class FilterModel final : public QIdentityProxyModel {
   public:
    explicit FilterModel(ScreenshotsFSModel* files) : m_files(files)
    {
        setSourceModel(files);
        m_pool.setMaxThreadCount(4);
        connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
            m_icons.remove(path);
            m_pending.remove(path);
            if (m_watched.remove(path) && m_watcher.files().contains(path))
                m_watcher.removePath(path);
            if (QFile::exists(path))
                refresh(path);
        });
    }

    ~FilterModel() override { m_pool.clear(); }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override
    {
        if (!sourceModel() || !index.isValid())
            return {};
        const auto source = mapToSource(index);
        if (role == Qt::DisplayRole || role == Qt::EditRole) {
            static const QRegularExpression suffix("\\.png$", QRegularExpression::CaseInsensitiveOption);
            return m_files->data(source, role).toString().remove(suffix);
        }
        if (role != Qt::DecorationRole)
            return m_files->data(source, role);

        const auto path = m_files->filePath(source);
        if (!path.endsWith(".png", Qt::CaseInsensitive))
            return m_files->data(source, role);
        if (const auto* icon = m_icons.object(path))
            return *icon;
        if (!m_pending.contains(path))
            const_cast<FilterModel*>(this)->requestThumbnail(path);
        return m_placeholder;
    }

    bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override
    {
        if (!sourceModel() || role != Qt::EditRole)
            return false;
        // QFileSystemModel needs a filter refresh to sort after a rename.
        m_files->setNameFilterDisables(true);
        m_files->setNameFilterDisables(false);
        return m_files->setData(mapToSource(index), value.toString() + ".png", role);
    }

   private:
    void refresh(const QString& path)
    {
        if (!sourceModel())
            return;
        const auto index = mapFromSource(m_files->index(path));
        if (index.isValid())
            emit dataChanged(index, index, { Qt::DecorationRole });
    }

    void requestThumbnail(const QString& path)
    {
        if (!m_watched.contains(path) && m_watcher.addPath(path))
            m_watched.insert(path);
        auto* job = new QFutureWatcher<QImage>(this);
        m_pending.insert(path, job);
        connect(job, &QFutureWatcher<QImage>::finished, this, [this, path, job] {
            job->deleteLater();
            // Discard an old decode if the file was replaced while it was running.
            if (m_pending.value(path) != job)
                return;
            m_pending.remove(path);
            const auto image = job->result();
            m_icons.insert(path, new QIcon(image.isNull() ? m_placeholder : QIcon(QPixmap::fromImage(image))));
            refresh(path);
        });
        job->setFuture(QtConcurrent::run(&m_pool, loadThumbnail, path));
    }

    ScreenshotsFSModel* m_files;
    QThreadPool m_pool;
    QFileSystemWatcher m_watcher;
    QSet<QString> m_watched;
    QHash<QString, QFutureWatcher<QImage>*> m_pending;
    QCache<QString, QIcon> m_icons{ 256 };
    const QIcon m_placeholder = QIcon::fromTheme("screenshot-placeholder");
};
}  // namespace

class CenteredEditingDelegate : public QStyledItemDelegate {
   public:
    explicit CenteredEditingDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}
    ~CenteredEditingDelegate() override = default;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto* widget = QStyledItemDelegate::createEditor(parent, option, index);
        if (auto* editor = dynamic_cast<QLineEdit*>(widget)) {
            editor->setAlignment(Qt::AlignHCenter);
            editor->setFrame(true);
            editor->setMaximumWidth(192);
        }
        return widget;
    }
};

ScreenshotsPage::ScreenshotsPage(QString path, QWidget* parent)
    : QMainWindow(parent), ui(new Ui::ScreenshotsPage), m_model(std::make_shared<ScreenshotsFSModel>()),
      m_filterModel(std::make_shared<FilterModel>(m_model.get())), m_folder(std::move(path))
{
    m_model->setFilter(QDir::Files);
    m_model->setReadOnly(false);
    m_model->setNameFilters({ "*.png" });
    m_model->setNameFilterDisables(false);
    // Sorts by modified date instead of creation date because that column is not available and would require subclassing, this should work
    // considering screenshots aren't modified after creation.
    constexpr int file_modified_column_index = 3;
    m_model->sort(file_modified_column_index, Qt::DescendingOrder);

    m_valid = FS::ensureFolderPathExists(m_folder);

    ui->setupUi(this);
    ui->toolBar->insertSpacer(ui->actionView_Folder);

    ui->listView->setIconSize(QSize(128, 128));
    ui->listView->setGridSize(QSize(192, 160));
    ui->listView->setSpacing(9);
    // ui->listView->setUniformItemSizes(true);
    ui->listView->setLayoutMode(QListView::Batched);
    ui->listView->setViewMode(QListView::IconMode);
    ui->listView->setResizeMode(QListView::Adjust);
    ui->listView->installEventFilter(this);
    ui->listView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->listView->setItemDelegate(new CenteredEditingDelegate(this));
    ui->listView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->listView, &QListView::customContextMenuRequested, this, &ScreenshotsPage::showContextMenu);
    connect(ui->listView, &QAbstractItemView::activated, this, &ScreenshotsPage::onItemActivated);
}

bool ScreenshotsPage::eventFilter(QObject* obj, QEvent* evt)
{
    if (obj != ui->listView || !ui->listView->selectionModel())
        return QWidget::eventFilter(obj, evt);
    if (evt->type() != QEvent::KeyPress) {
        return QWidget::eventFilter(obj, evt);
    }
    const auto* keyEvent = static_cast<const QKeyEvent*>(evt);

    if (keyEvent->matches(QKeySequence::Copy)) {
        on_actionCopy_File_s_triggered();
        return true;
    }

    switch (keyEvent->key()) {
        case Qt::Key_Delete:
            on_actionDelete_triggered();
            return true;
        case Qt::Key_F2:
            on_actionRename_triggered();
            return true;
        default:
            break;
    }
    return QWidget::eventFilter(obj, evt);
}

void ScreenshotsPage::retranslate()
{
    ui->retranslateUi(this);
}

ScreenshotsPage::~ScreenshotsPage()
{
    delete ui;
}

void ScreenshotsPage::showContextMenu(const QPoint& pos)
{
    auto menu = ui->toolBar->createContextMenu(this, tr("Context menu"));

    if (selectedFiles().size() > 1) {
        menu->removeAction(ui->actionCopy_Image);
    }

    menu->exec(ui->listView->mapToGlobal(pos));
    delete menu;
}

QMenu* ScreenshotsPage::createPopupMenu()
{
    QMenu* filteredMenu = QMainWindow::createPopupMenu();
    filteredMenu->removeAction(ui->toolBar->toggleViewAction());
    return filteredMenu;
}

void ScreenshotsPage::onItemActivated(QModelIndex index) const
{
    if (!index.isValid())
        return;
    DesktopServices::openPath(m_model->fileInfo(m_filterModel->mapToSource(index)));
}

QFileInfoList ScreenshotsPage::selectedFiles() const
{
    QFileInfoList files;
    const auto* selection = ui->listView->selectionModel();
    if (!selection)
        return files;
    for (const auto& index : selection->selectedIndexes()) {
        const auto source = m_filterModel->mapToSource(index);
        if (source.isValid() && source.column() == 0)
            files.append(m_model->fileInfo(source));
    }
    return files;
}

void ScreenshotsPage::onCurrentSelectionChanged() const
{
    const auto files = selectedFiles();
    bool allReadable = !files.isEmpty();
    bool allWritable = !files.isEmpty();
    for (const auto& file : files) {
        allReadable &= file.isReadable();
        allWritable &= file.isWritable();
    }
    ui->actionUpload->setEnabled(allReadable);
    ui->actionCopy_Image->setEnabled(allReadable && files.size() == 1);
    ui->actionCopy_File_s->setEnabled(allReadable);
    ui->actionDelete->setEnabled(allWritable);
    ui->actionRename->setEnabled(allWritable && files.size() == 1);
}

void ScreenshotsPage::on_actionView_Folder_triggered() const
{
    DesktopServices::openPath(m_folder, true);
}

void ScreenshotsPage::on_actionUpload_triggered()
{
    const auto selection = selectedFiles();
    if (selection.isEmpty())
        return;

    QString text;
    QUrl baseUrl(BuildConfig.IMGUR_BASE_URL);
    if (selection.size() > 1)
        text = tr("You are about to upload %1 screenshots to %2.\n"
                  "You should double-check for personal information.\n\n"
                  "Are you sure?")
                   .arg(QString::number(selection.size()), baseUrl.host());
    else
        text = tr("You are about to upload the selected screenshot to %1.\n"
                  "You should double-check for personal information.\n\n"
                  "Are you sure?")
                   .arg(baseUrl.host());

    auto response = CustomMessageBox::selectable(this, tr("Confirm Upload"), text, QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No,
                                                 QMessageBox::No)
                        ->exec();

    if (response != QMessageBox::Yes)
        return;

    QList<ScreenShot::Ptr> uploaded;
    auto job = NetJob::Ptr(new NetJob("Screenshot Upload", APPLICATION->network()));

    ProgressDialog dialog(this);
    dialog.showSkipButton();

    if (selection.size() < 2) {
        const auto& info = selection.first();
        auto screenshot = std::make_shared<ScreenShot>(info);
        job->addNetAction(ImgurAPI::makeUpload(screenshot).first);

        connect(job.get(), &Task::failed, this, [this](const QString& reason) {
            CustomMessageBox::selectable(this, tr("Failed to upload screenshots!"), reason, QMessageBox::Critical)->show();
        });
        connect(job.get(), &Task::aborted, this, [this] {
            CustomMessageBox::selectable(this, tr("Screenshots upload aborted"), tr("The task has been aborted by the user."),
                                         QMessageBox::Information)
                ->show();
        });

        m_uploadActive = true;

        if (dialog.execWithTask(job.get()) == QDialog::Accepted) {
            auto link = screenshot->m_url;
            QClipboard* clipboard = QApplication::clipboard();
            clipboard->setText(link);
            CustomMessageBox::selectable(
                this, tr("Upload finished"),
                tr("The <a href=\"%1\">link  to the uploaded screenshot</a> has been placed in your clipboard.").arg(link.toHtmlEscaped()),
                QMessageBox::Information)
                ->exec();
        }

        m_uploadActive = false;
        return;
    }

    for (const auto& info : selection) {
        auto screenshot = std::make_shared<ScreenShot>(info);
        uploaded.push_back(screenshot);
        job->addNetAction(ImgurAPI::makeUpload(screenshot).first);
    }
    SequentialTask task;
    auto albumTask = NetJob::Ptr(new NetJob("Imgur Album Creation", APPLICATION->network()));
    auto [imgurAlbum, imgurResult] = ImgurAPI::makeAlbum(uploaded);
    albumTask->addNetAction(imgurAlbum);
    task.addTask(job);
    task.addTask(albumTask);

    connect(&task, &Task::failed, this, [this](const QString& reason) {
        CustomMessageBox::selectable(this, tr("Failed to upload screenshots!"), reason, QMessageBox::Critical)->show();
    });
    connect(&task, &Task::aborted, this, [this] {
        CustomMessageBox::selectable(this, tr("Screenshots upload aborted"), tr("The task has been aborted by the user."),
                                     QMessageBox::Information)
            ->show();
    });

    m_uploadActive = true;
    if (dialog.execWithTask(&task) == QDialog::Accepted) {
        if (imgurResult->id.isEmpty()) {
            CustomMessageBox::selectable(this, tr("Failed to upload screenshots!"), tr("Unknown error"), QMessageBox::Warning)->exec();
        } else {
            auto link = QString("https://imgur.com/a/%1").arg(imgurResult->id);
            QClipboard* clipboard = QApplication::clipboard();
            clipboard->setText(link);
            CustomMessageBox::selectable(
                this, tr("Upload finished"),
                tr("The <a href=\"%1\">link  to the uploaded album</a> has been placed in your clipboard.").arg(link.toHtmlEscaped()),
                QMessageBox::Information)
                ->exec();
        }
    }
    m_uploadActive = false;
}

void ScreenshotsPage::on_actionCopy_Image_triggered() const
{
    const auto files = selectedFiles();
    if (files.size() != 1)
        return;
    const QImage image(files.first().absoluteFilePath());
    if (!image.isNull())
        QApplication::clipboard()->setImage(image, QClipboard::Clipboard);
}

void ScreenshotsPage::on_actionCopy_File_s_triggered() const
{
    const auto files = selectedFiles();
    if (files.isEmpty())
        return;
    QList<QUrl> urls;
    for (const auto& file : files)
        urls.append(QUrl::fromLocalFile(file.absoluteFilePath()));
    auto* data = new QMimeData();
    data->setUrls(urls);
    QApplication::clipboard()->setMimeData(data);
}

void ScreenshotsPage::on_actionDelete_triggered()
{
    const auto files = selectedFiles();
    if (files.isEmpty())
        return;
    const auto text = files.size() > 1
        ? tr("You are about to delete %n screenshots.\n"
             "This may be permanent and they will be gone from the folder.\n\n"
             "Are you sure?", "", static_cast<int>(files.size()))
        : tr("You are about to delete the selected screenshot.\n"
             "This may be permanent and it will be gone from the folder.\n\n"
             "Are you sure?");
    if (CustomMessageBox::selectable(this, tr("Confirm Deletion"), text, QMessageBox::Warning,
                                     QMessageBox::Yes | QMessageBox::No, QMessageBox::No)->exec() != QMessageBox::Yes)
        return;
    for (const auto& file : files) {
        const auto path = file.absoluteFilePath();
        if (!FS::trash(path)) {
            const auto index = m_model->index(path);
            if (index.isValid() && m_model->fileInfo(index).isFile())
                m_model->remove(index);
        }
    }
}

void ScreenshotsPage::on_actionRename_triggered() const
{
    const auto* selection = ui->listView->selectionModel();
    if (!selection)
        return;
    const auto indexes = selection->selectedIndexes();
    if (indexes.size() == 1)
        ui->listView->edit(indexes.first());
}

void ScreenshotsPage::openedImpl()
{
    if (!m_valid) {
        m_valid = FS::ensureFolderPathExists(m_folder);
    }
    if (m_valid) {
        QString path = QDir(m_folder).absolutePath();
        auto idx = m_model->setRootPath(path);
        if (idx.isValid()) {
            ui->listView->setModel(m_filterModel.get());
            connect(ui->listView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                    &ScreenshotsPage::onCurrentSelectionChanged, Qt::UniqueConnection);
            ui->listView->setRootIndex(m_filterModel->mapFromSource(idx));
        } else {
            ui->listView->setModel(nullptr);
        }
    }

    onCurrentSelectionChanged();
    auto const setting_name = QString("WideBarVisibility_%1").arg(id());
    m_wide_bar_setting = APPLICATION->settings()->getOrRegisterSetting(setting_name);

    ui->toolBar->setVisibilityState(QByteArray::fromBase64(m_wide_bar_setting->get().toString().toUtf8()));
}

void ScreenshotsPage::closedImpl()
{
    if (m_wide_bar_setting)
        m_wide_bar_setting->set(QString::fromUtf8(ui->toolBar->getVisibilityState().toBase64()));
}
