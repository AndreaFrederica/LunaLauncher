// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Lenny McLennington <lenny@sneed.church>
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

#include "GuiUtil.h"

#include <QApplication>
#include <utility>
#include <QClipboard>
#include <QFileDialog>
#include <QStandardPaths>

#include "FileSystem.h"
#include "logs/AnonymizeLog.h"
#include "net/NetJob.h"
#include "net/Request.h"
#include "net/PasteUpload.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/dialogs/ProgressDialog.h"

#include <BuildConfig.h>
#include <DesktopServices.h>
#include <settings/SettingsObject.h>
#include "Application.h"

Result<std::optional<QString>> GuiUtil::uploadPaste(const QString& name, const QFileInfo& filePath, QWidget* parentWidget)
{
    try {
        return uploadPaste(name, QString::fromUtf8(FS::read(filePath.absoluteFilePath())), parentWidget);
    } catch (const FS::FileSystemException& error) {
        return std::unexpected(error.cause());
    }
}

Result<std::optional<QString>> GuiUtil::uploadPaste(const QString& name, const QString& text, QWidget* parentWidget)
{
    ProgressDialog dialog(parentWidget);
    const PasteUpload::Type pasteType(APPLICATION->settings()->get("PastebinType").toInt());
    auto baseURL = APPLICATION->settings()->get("PastebinCustomAPIBase").toString();
    bool shouldTruncate = false;

    if (baseURL.isEmpty())
        baseURL = pasteType.defaultBase();

    const QUrl url(baseURL);
    if (!pasteType.isValid() || !url.isValid() || url.host().isEmpty() || (url.scheme() != "https" && url.scheme() != "http"))
        return std::unexpected(QObject::tr("Invalid paste service or URL."));

    auto response = CustomMessageBox::selectable(parentWidget, QObject::tr("Confirm Upload"),
                                                 QObject::tr("You are about to upload \"%1\" to %2.\n"
                                                             "You should double-check for personal information.\n\n"
                                                             "Are you sure?")
                                                     .arg(name, url.host()),
                                                 QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                        ->exec();

    if (response != QMessageBox::Yes)
        return {};

    if (pasteType.value() == PasteUpload::Type::Mclogs && text.count("\n") >= PasteUpload::MaxMclogsLines) {
        auto truncateResponse = CustomMessageBox::selectable(
                                    parentWidget, QObject::tr("Confirm Truncation"),
                                    QObject::tr("The log has %1 lines, exceeding mclo.gs' limit of %2.\n"
                                                "The launcher can keep the first %3 and last %4 lines, trimming the middle.\n\n"
                                                "If you choose 'No', mclo.gs will only keep the first %2 lines, cutting off "
                                                "potentially useful info like crashes at the end.\n\n"
                                                "Proceed with truncation?")
                                        .arg(text.count("\n") + 1)
                                        .arg(PasteUpload::MaxMclogsLines)
                                        .arg(PasteUpload::InitialMclogsLines)
                                        .arg(PasteUpload::FinalMclogsLines),
                                    QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::No)
                                    ->exec();

        if (truncateResponse == QMessageBox::Cancel) {
            return {};
        }
        shouldTruncate = truncateResponse == QMessageBox::Yes;
    }

    QString textToUpload = text;
    if (shouldTruncate) {
        textToUpload = PasteUpload::truncateLogForMclogs(text);
    }

    auto job = NetJob::Ptr(new NetJob("Log Upload", APPLICATION->network()));

    auto [pasteJob, link] = pasteType.make(std::move(textToUpload), baseURL);
    if (!pasteJob)
        return std::unexpected(QObject::tr("Invalid paste service or URL."));
    job->addNetAction(pasteJob);
    QObject::connect(job.get(), &Task::aborted, &dialog, [parentWidget] {
        CustomMessageBox::selectable(parentWidget, QObject::tr("Logs upload aborted"),
                                     QObject::tr("The task has been aborted by the user."), QMessageBox::Information)
            ->show();
    });

    dialog.execWithTask(job.get());
    if (job->wasSuccessful()) {
        setClipboardText(*link);
        CustomMessageBox::selectable(
            parentWidget, QObject::tr("Upload finished"),
            QObject::tr("The <a href=\"%1\">link to the uploaded log</a> has been placed in your clipboard.").arg(link->toHtmlEscaped()),
            QMessageBox::Information)
            ->exec();
        return std::optional<QString>{ *link };
    }
    if (job->getState() == Task::State::Failed)
        return std::unexpected(job->failReason());
    return {};
}

void GuiUtil::setClipboardText(QString text)
{
    anonymizeLog(text);
    QApplication::clipboard()->setText(text);
}

static QStringList browseForFileInternal(const QString& context,
                                         const QString& caption,
                                         const QString& filter,
                                         const QString& defaultPath,
                                         QWidget* parentWidget,
                                         bool single)
{
    static QMap<QString, QString> savedPaths;

    QFileDialog w(parentWidget, caption);
    QSet<QString> locations;
    auto f = [&locations](QStandardPaths::StandardLocation l) {
        QString location = QStandardPaths::writableLocation(l);
        QFileInfo finfo(location);
        if (!finfo.exists()) {
            return;
        }
        locations.insert(location);
    };
    f(QStandardPaths::DesktopLocation);
    f(QStandardPaths::DocumentsLocation);
    f(QStandardPaths::DownloadLocation);
    f(QStandardPaths::HomeLocation);
    QList<QUrl> urls;
    for (const auto& location : locations) {
        urls.append(QUrl::fromLocalFile(location));
    }
    urls.append(QUrl::fromLocalFile(defaultPath));

    w.setFileMode(single ? QFileDialog::ExistingFile : QFileDialog::ExistingFiles);
    w.setAcceptMode(QFileDialog::AcceptOpen);
    w.setNameFilter(filter);

    QString pathToOpen;
    if (savedPaths.contains(context)) {
        pathToOpen = savedPaths[context];
    } else {
        pathToOpen = defaultPath;
    }
    if (!pathToOpen.isEmpty()) {
        QFileInfo finfo(pathToOpen);
        if (finfo.exists() && finfo.isDir()) {
            w.setDirectory(finfo.absoluteFilePath());
        }
    }

    w.setSidebarUrls(urls);

    if (w.exec()) {
        savedPaths[context] = w.directory().absolutePath();
        return w.selectedFiles();
    }
    savedPaths[context] = w.directory().absolutePath();
    return {};
}

QString GuiUtil::browseForFile(const QString& context, const QString& caption, const QString& filter, const QString& defaultPath, QWidget* parentWidget)
{
    auto resultList = browseForFileInternal(context, caption, filter, defaultPath, parentWidget, true);
    if (!resultList.isEmpty()) {
        return resultList[0];
    }
    return QString();
}

QStringList GuiUtil::browseForFiles(const QString& context, const QString& caption, const QString& filter, const QString& defaultPath, QWidget* parentWidget)
{
    return browseForFileInternal(context, caption, filter, defaultPath, parentWidget, false);
}
