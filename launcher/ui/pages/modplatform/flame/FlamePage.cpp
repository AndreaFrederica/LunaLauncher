// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 Jamie Mansfield <jmansfield@cadixdev.org>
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

#include "FlamePage.h"
#include "Version.h"
#include "modplatform/ModIndex.h"
#include "modplatform/ResourceAPI.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui/widgets/ModFilterWidget.h"
#include "ui_FlamePage.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPointer>
#include <QSignalBlocker>
#include <memory>

#include "Application.h"
#include "modplatform/ModApiMirror.h"
#include "net/ApiRequest.h"
#include "net/NetJob.h"

#include "FlameModel.h"
#include "InstanceImportTask.h"
#include "StringUtils.h"
#include "modplatform/flame/FlameAPI.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include "ui/widgets/ProjectItem.h"

static FlameAPI api;

FlamePage::FlamePage(NewInstanceDialog* dialog, QWidget* parent)
    : QWidget(parent), m_ui(new Ui::FlamePage), m_dialog(dialog), m_fetch_progress(this, false)
{
    m_ui->setupUi(this);
    m_ui->searchEdit->installEventFilter(this);
    m_listModel = new Flame::ListModel(this);
    m_ui->packView->setModel(m_listModel);

    m_ui->versionSelectionBox->view()->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_ui->versionSelectionBox->view()->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_ui->versionSelectionBox->view()->parentWidget()->setMaximumHeight(300);

    m_search_timer.setTimerType(Qt::TimerType::CoarseTimer);
    m_search_timer.setSingleShot(true);
    connect(m_ui->searchEdit, &QLineEdit::textEdited, this, [this] { m_search_timer.start(350); });

    connect(&m_search_timer, &QTimer::timeout, this, &FlamePage::triggerSearch);

    m_fetch_progress.hideIfInactive(true);
    m_fetch_progress.setFixedHeight(24);
    m_fetch_progress.progressFormat("");

    m_ui->verticalLayout->insertWidget(2, &m_fetch_progress);

    // index is used to set the sorting with the curseforge api
    m_ui->sortByBox->addItem(tr("Sort by Featured"));
    m_ui->sortByBox->addItem(tr("Sort by Popularity"));
    m_ui->sortByBox->addItem(tr("Sort by Last Updated"));
    m_ui->sortByBox->addItem(tr("Sort by Name"));
    m_ui->sortByBox->addItem(tr("Sort by Author"));
    m_ui->sortByBox->addItem(tr("Sort by Total Downloads"));

    connect(m_ui->sortByBox, &QComboBox::currentIndexChanged, this, &FlamePage::triggerSearch);
    connect(m_ui->packView->selectionModel(), &QItemSelectionModel::currentChanged, this, &FlamePage::onSelectionChanged);
    connect(m_ui->versionSelectionBox, &QComboBox::currentIndexChanged, this, &FlamePage::onVersionSelectionChanged);

    m_ui->packView->setItemDelegate(new ProjectItemDelegate(this));
    m_ui->packDescription->setMetaEntry("FlamePacks");
    createFilterWidget();
}

FlamePage::~FlamePage()
{
    cancelSelectionRequests();
    delete m_ui;
}

bool FlamePage::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_ui->searchEdit && event->type() == QEvent::KeyPress) {
        QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            triggerSearch();
            keyEvent->accept();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool FlamePage::shouldDisplay() const
{
    return true;
}

void FlamePage::retranslate()
{
    m_ui->retranslateUi(this);
}

void FlamePage::openedImpl()
{
    m_dialog->setSuggestedPack();
    triggerSearch();
}

void FlamePage::closedImpl()
{
    m_search_timer.stop();
    cancelSelectionRequests();
}

void FlamePage::triggerSearch()
{
    m_search_timer.stop();
    m_ui->packView->selectionModel()->setCurrentIndex({}, QItemSelectionModel::SelectionFlag::ClearAndSelect);
    m_ui->packView->clearSelection();
    m_ui->packDescription->clear();
    m_ui->versionSelectionBox->clear();
    bool filterChanged = m_filterWidget->changed();
    m_listModel->searchWithTerm(m_ui->searchEdit->text(), m_ui->sortByBox->currentIndex(), m_filterWidget->getFilter(), filterChanged);
    m_fetch_progress.watch(m_listModel->activeSearchJob().get());
}

void FlamePage::cancelSelectionRequests()
{
    // Invalidate before abort: callbacks can run synchronously, even on A -> B -> A.
    ++m_selectionGeneration;
    for (auto* job : { &m_job, &m_extraJob }) {
        if (*job && (*job)->isRunning())
            (*job)->abort();
        job->reset();
    }
}

void FlamePage::onSelectionChanged(QModelIndex curr, [[maybe_unused]] QModelIndex prev)
{
    cancelSelectionRequests();
    m_current.reset();
    m_selected_version_index = -1;
    m_ui->versionSelectionBox->clear();
    m_ui->packDescription->clear();
    if (isOpened)
        m_dialog->setSuggestedPack();
    if (!isOpened || !curr.isValid())
        return;

    m_current = m_listModel->data(curr, Qt::UserRole).value<ModPlatform::IndexedPack::Ptr>();
    if (!m_current)
        return;

    const auto isCurrent = [page = QPointer<FlamePage>(this), generation = m_selectionGeneration, curr] {
        return page && page->m_selectionGeneration == generation && page->m_current && page->m_ui->packView->currentIndex() == curr;
    };
    updateUi();
    if (!m_current->extraDataLoaded) {
        // getProjectInfo calls loadBody synchronously. The list already supplies links and authors.
        auto job = makeShared<NetJob>(QStringLiteral("Flame::ModpackDescription"), APPLICATION->network());
        job->setAskRetry(false);
        const auto url = QString(ModApiMirror::curseForgeBaseUrl() + "/mods/%1/description").arg(m_current->addonId.toString());
        auto [action, response] = Net::ApiRequest::makeByteArray(QUrl(url));
        job->addNetAction(action);
        connect(job.get(), &Task::succeeded, this, [this, isCurrent, response] {
            if (!isCurrent())
                return;
            const auto body = QJsonDocument::fromJson(*response).object().value("data");
            if (!body.isString()) {
                qWarning() << "Invalid CurseForge description for" << m_current->addonId;
                return;
            }
            m_current->extraData.body = body.toString();
            m_current->extraDataLoaded = true;
            updateUi();
        });
        connect(job.get(), &Task::failed, this, [isCurrent](const QString& reason) {
            if (isCurrent())
                qWarning() << "Could not load CurseForge description:" << reason;
        });
        m_extraJob = job;
        job->start();
    }

    if (m_current->versionsLoaded && !m_filterWidget->changed()) {
        showVersions();
        return;
    }
    ResourceAPI::Callback<QVector<ModPlatform::IndexedVersion>> callbacks{};
    callbacks.on_succeed = [this, isCurrent](auto& versions) {
        if (!isCurrent())
            return;
        // The model stores the same shared pack; never replace the concurrently loaded body.
        m_current->versions = versions;
        if (auto filter = m_filterWidget->getFilter()) {
            m_current->versions.removeIf([&filter](const auto& version) { return !filter->checkModpackFilters(version); });
        }
        m_current->versionsLoaded = true;
        showVersions();
    };
    callbacks.on_fail = [this, isCurrent](const QString& reason, int) {
        if (!isCurrent())
            return;
        auto* error = CustomMessageBox::selectable(this, tr("Error"), reason, QMessageBox::Critical);
        error->setAttribute(Qt::WA_DeleteOnClose);
        error->open();
    };
    m_job = api.getProjectVersions({ m_current, {}, {}, ModPlatform::ResourceType::Modpack }, std::move(callbacks));
    if (m_job)
        m_job->start();
}

void FlamePage::showVersions()
{
    auto* box = m_ui->versionSelectionBox;
    const QSignalBlocker blocker(box);
    box->clear();
    for (const auto& version : m_current->versions)
        box->addItem(version.getVersionDisplayString(), version.downloadUrl);
    if (box->count() == 0)
        box->addItem(tr("No version is available!"), -1);
    onVersionSelectionChanged(box->currentIndex());
}

void FlamePage::suggestCurrent()
{
    if (!isOpened) {
        return;
    }

    if (!m_current || m_selected_version_index < 0 || m_selected_version_index >= m_current->versions.size()) {
        m_dialog->setSuggestedPack();
        return;
    }

    auto version = m_current->versions.at(m_selected_version_index);

    QMap<QString, QString> extra_info;
    extra_info.insert("pack_id", m_current->addonId.toString());
    extra_info.insert("pack_version_id", version.fileId.toString());

    m_dialog->setSuggestedPack(m_current->name, new InstanceImportTask(version.downloadUrl, this, std::move(extra_info)));
    QString editedLogoName = "curseforge_" + m_current->logoName;
    m_listModel->getLogo(m_current->logoName, m_current->logoUrl,
                         [page = QPointer<FlamePage>(this), generation = m_selectionGeneration, editedLogoName](QString logo) {
                             if (page && page->isOpened && page->m_selectionGeneration == generation && page->m_selected_version_index >= 0)
                                 page->m_dialog->setSuggestedIconFromFile(logo, editedLogoName);
                         });
}

void FlamePage::onVersionSelectionChanged(int index)
{
    bool is_blocked = false;
    m_ui->versionSelectionBox->itemData(index).toInt(&is_blocked);

    if (!m_current || index < 0 || index >= m_current->versions.size() || is_blocked) {
        m_selected_version_index = -1;
        if (index >= 0)
            suggestCurrent();
        return;
    }

    m_selected_version_index = index;

    Q_ASSERT(m_current->versions.at(m_selected_version_index).downloadUrl == m_ui->versionSelectionBox->currentData().toString());

    suggestCurrent();
}

void FlamePage::updateUi()
{
    QString text = "";
    QString name = m_current->name.toHtmlEscaped();

    if (m_current->websiteUrl.isEmpty())
        text = name;
    else
        text = "<a href=\"" + m_current->websiteUrl.toHtmlEscaped() + "\">" + name + "</a>";
    if (!m_current->authors.empty()) {
        auto authorToStr = [](ModPlatform::ModpackAuthor& author) {
            if (author.url.isEmpty()) {
                return author.name.toHtmlEscaped();
            }
            return QString("<a href=\"%1\">%2</a>").arg(author.url.toHtmlEscaped(), author.name.toHtmlEscaped());
        };
        QStringList authorStrs;
        for (auto& author : m_current->authors) {
            authorStrs.push_back(authorToStr(author));
        }
        text += "<br>" + tr(" by ") + authorStrs.join(", ");
    }

    if (!m_current->extraData.issuesUrl.isEmpty() || !m_current->extraData.sourceUrl.isEmpty() ||
        !m_current->extraData.wikiUrl.isEmpty()) {
        text += "<br><br>" + tr("External links:") + "<br>";
    }

    if (!m_current->extraData.issuesUrl.isEmpty())
        text += "- " + tr("Issues: <a href=\"%1\">%1</a>").arg(m_current->extraData.issuesUrl.toHtmlEscaped()) + "<br>";
    if (!m_current->extraData.wikiUrl.isEmpty())
        text += "- " + tr("Wiki: <a href=\"%1\">%1</a>").arg(m_current->extraData.wikiUrl.toHtmlEscaped()) + "<br>";
    if (!m_current->extraData.sourceUrl.isEmpty())
        text += "- " + tr("Source code: <a href=\"%1\">%1</a>").arg(m_current->extraData.sourceUrl.toHtmlEscaped()) + "<br>";

    text += "<hr>";
    text += m_current->extraData.body.isEmpty() ? m_current->description.toHtmlEscaped() : m_current->extraData.body;

    m_ui->packDescription->setHtml(StringUtils::htmlListPatch(text));
    m_ui->packDescription->flush();
}

QString FlamePage::getSerachTerm() const
{
    return m_ui->searchEdit->text();
}

void FlamePage::setSearchTerm(QString term)
{
    m_ui->searchEdit->setText(term);
}

void FlamePage::createFilterWidget()
{
    auto widget = ModFilterWidget::create(nullptr, false);
    m_filterWidget.swap(widget);
    auto old = m_ui->splitter->replaceWidget(0, m_filterWidget.get());
    // because we replaced the widget we also need to delete it
    if (old) {
        delete old;
    }

    connect(m_ui->filterButton, &QPushButton::clicked, this, [this] { m_filterWidget->setHidden(!m_filterWidget->isHidden()); });

    connect(m_filterWidget.get(), &ModFilterWidget::filterChanged, this, &FlamePage::triggerSearch);
    auto [task, response] = FlameAPI::getCategories(ModPlatform::ResourceType::Modpack);
    m_categoriesTask = task;
    connect(m_categoriesTask.get(), &Task::succeeded, this, [this, response]() {
        auto categories = FlameAPI::loadModCategories(*response);
        m_filterWidget->setCategories(categories);
    });
    m_categoriesTask->start();
}
