// SPDX-FileCopyrightText: 2023 flowln <flowlnlnln@gmail.com>
//
// SPDX-License-Identifier: GPL-3.0-only AND Apache-2.0
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
 *  Copyright (c) 2023 Trial97 <alexandru.tripon97@gmail.com>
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

#include "ResourcePage.h"
#include "Json.h"
#include "mcmod/McModIndex.h"
#include "modplatform/ModIndex.h"
#include "ui/dialogs/CustomMessageBox.h"
#include "ui_ResourcePage.h"

#include <StringUtils.h>
#include <QDesktopServices>
#include <QKeyEvent>
#include <QDebug>

#include "Markdown.h"

#include "Application.h"
#include "ui/dialogs/ResourceDownloadDialog.h"
#include "ui/pages/modplatform/ResourceModel.h"
#include "ui/widgets/ProjectItem.h"

namespace ResourceDownload {

ResourcePage::ResourcePage(ResourceDownloadDialog* parent, BaseInstance& base_instance)
    : QWidget(parent), m_baseInstance(base_instance), m_ui(new Ui::ResourcePage), m_parentDialog(parent), m_fetchProgress(this, false)
{
    m_ui->setupUi(this);

    m_ui->searchEdit->installEventFilter(this);
    connect(m_ui->searchEdit, &QLineEdit::textEdited, this, [this] { m_searchTimer.start(350); });
    // Only a user action should replace a queued download, not rebuilding the list.
    connect(m_ui->versionSelectionBox, &QComboBox::activated, this, [this](int row) {
        auto pack = getCurrentPack();
        const int index = m_ui->versionSelectionBox->itemData(row).toInt();
        if (row >= 0 && pack && pack->versionsLoaded && index >= 0 && index < pack->versions.size() &&
            pack->isAnyVersionSelected() && !pack->isVersionSelected(index)) {
            addResourceToDialog(pack, pack->versions[index]);
            updateSelectionButton();
        }
    });

    m_ui->versionSelectionBox->view()->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_ui->versionSelectionBox->view()->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_ui->versionSelectionBox->view()->parentWidget()->setMaximumHeight(300);

    m_searchTimer.setTimerType(Qt::TimerType::CoarseTimer);
    m_searchTimer.setSingleShot(true);

    connect(&m_searchTimer, &QTimer::timeout, this, &ResourcePage::triggerSearch);

    // hide progress bar to prevent weird artifact
    m_fetchProgress.hide();
    m_fetchProgress.hideIfInactive(true);
    m_fetchProgress.setFixedHeight(24);
    m_fetchProgress.progressFormat("");

    m_ui->verticalLayout->insertWidget(1, &m_fetchProgress);

    auto delegate = new ProjectItemDelegate(this);
    m_ui->packView->setItemDelegate(delegate);
    m_ui->packView->installEventFilter(this);
    m_ui->packView->viewport()->installEventFilter(this);

    connect(m_ui->packDescription, &QTextBrowser::anchorClicked, this, &ResourcePage::openUrl);

    connect(m_ui->packView, &QAbstractItemView::doubleClicked, this, &ResourcePage::onResourceToggle);
    connect(delegate, &ProjectItemDelegate::checkboxClicked, this, &ResourcePage::onResourceToggle);
}

ResourcePage::~ResourcePage()
{
    delete m_ui;
    if (m_model)
        delete m_model;
}

void ResourcePage::retranslate()
{
    m_ui->retranslateUi(this);
}

void ResourcePage::openedImpl()
{
    if (!supportsFiltering()) {
        m_ui->resourceFilterButton->setVisible(false);
        m_ui->filterWidget->hide();
    }

    //: String in the search bar of the mod downloading dialog
    m_ui->searchEdit->setPlaceholderText(tr("Search for %1...").arg(resourcesString()));
    m_ui->resourceSelectionButton->setText(tr("Select %1 for download").arg(resourceString()));

    const auto pack = getCurrentPack();
    if (pack && pack->versionsLoaded)
        versionListUpdated(m_ui->packView->currentIndex());
    else if (!pack && !m_doNotJumpToMod)
        triggerSearch();
    updateSelectionButton();
    m_ui->searchEdit->setFocus();
}

auto ResourcePage::eventFilter(QObject* watched, QEvent* event) -> bool
{
    if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (watched == m_ui->searchEdit) {
            if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
                m_searchTimer.stop();
                triggerSearch();
                keyEvent->accept();
                return true;
            }
        } else if (watched == m_ui->packView) {
            // stop the event from going to the confirm button
            if (keyEvent->key() == Qt::Key_Return) {
                onResourceToggle(m_ui->packView->currentIndex());
                keyEvent->accept();
                return true;
            }
        }
    } else if (watched == m_ui->packView->viewport() && event->type() == QEvent::MouseButtonPress) {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);

        if (mouseEvent->button() == Qt::MiddleButton) {
            onResourceToggle(m_ui->packView->indexAt(mouseEvent->pos()));
            return true;
        }
    }

    return QWidget::eventFilter(watched, event);
}

QString ResourcePage::getSearchTerm() const
{
    return m_ui->searchEdit->text();
}

void ResourcePage::setSearchTerm(QString term)
{
    m_ui->searchEdit->setText(term);
}

void ResourcePage::addSortings()
{
    Q_ASSERT(m_model);
    m_model->setResourceList(m_parentDialog->getBaseModel());
    connect(m_model, &ResourceModel::versionLoadFailed, this, [this](const QModelIndex& index) {
        m_enableQueue.remove(index.row());
        if (index == m_ui->packView->currentIndex()) {
            m_ui->versionSelectionBox->clear();
            m_ui->versionSelectionBox->addItem(tr("Could not load versions."), -1);
            m_ui->resourceSelectionButton->setText(tr("Cannot select invalid version :("));
        }
    });

    auto sorts = m_model->getSortingMethods();
    std::sort(sorts.begin(), sorts.end(), [](auto const& l, auto const& r) { return l.index < r.index; });

    for (auto&& sorting : sorts)
        m_ui->sortByBox->addItem(sorting.readable_name, QVariant(sorting.index));
}

bool ResourcePage::setCurrentPack(ModPlatform::IndexedPack::Ptr pack)
{
    QVariant v;
    v.setValue(pack);
    return m_model->setData(m_ui->packView->currentIndex(), v, Qt::UserRole);
}

ModPlatform::IndexedPack::Ptr ResourcePage::getCurrentPack() const
{
    return m_model->data(m_ui->packView->currentIndex(), Qt::UserRole).value<ModPlatform::IndexedPack::Ptr>();
}

void ResourcePage::updateUi(const QModelIndex& index)
{
    if (index != m_ui->packView->currentIndex())
        return;

    auto current_pack = getCurrentPack();
    if (!current_pack) {
        m_ui->packDescription->setHtml({});
        m_ui->packDescription->flush();
        return;
    }
    QString text = "";
    QString name = current_pack->name;

    if (current_pack->websiteUrl.isEmpty())
        text = name;
    else
        text = "<a href=\"" + current_pack->websiteUrl + "\">" + name + "</a>";

    if (!current_pack->authors.empty()) {
        auto authorToStr = [](ModPlatform::ModpackAuthor& author) -> QString {
            if (author.url.isEmpty()) {
                return author.name;
            }
            return QString("<a href=\"%1\">%2</a>").arg(author.url, author.name);
        };
        QStringList authorStrs;
        for (auto& author : current_pack->authors) {
            authorStrs.push_back(authorToStr(author));
        }
        text += "<br>" + tr(" by ") + authorStrs.join(", ");
    }

    if (supportsMcModLinks() && APPLICATION->settings()->get("McModSearchEnabled").toBool() &&
        current_pack->provider != ModPlatform::ResourceProvider::HANGAR) {
        const auto provider = current_pack->provider == ModPlatform::ResourceProvider::MODRINTH
                                  ? QStringLiteral("modrinth")
                                  : QStringLiteral("curseforge");
        auto mcmod = McMod::Index::instance().findByProviderId(provider, current_pack->addonId.toString());
        if (!mcmod && provider == QStringLiteral("curseforge"))
            mcmod = McMod::Index::instance().findByProviderId(provider, current_pack->slug);
        if (!mcmod)
            mcmod = McMod::Index::instance().find({}, current_pack->name);

        const auto mcmodUrl = mcmod ? McMod::Index::pageUrl(mcmod->project.id) : McMod::Index::searchUrl(current_pack->name);
        const auto mcmodName = mcmod ? mcmod->project.mainName : tr("Search on MC百科");
        text += QStringLiteral("<br>%1 <a href=\"%2\">%3</a>")
                    .arg(tr("MC百科:"), mcmodUrl.toHtmlEscaped(), mcmodName.toHtmlEscaped());
    }

    if (current_pack->extraDataLoaded) {
        if (current_pack->extraData.status == "archived") {
            text += "<br><br>" + tr("<b>This project has been archived. It will not receive any further updates unless the author decides "
                                    "to unarchive the project.</b>");
        }

        if (!current_pack->extraData.donate.isEmpty()) {
            text += "<br><br>" + tr("Donate information: ");
            auto donateToStr = [](ModPlatform::DonationData& donate) -> QString {
                return QString("<a href=\"%1\">%2</a>").arg(donate.url, donate.platform);
            };
            QStringList donates;
            for (auto& donate : current_pack->extraData.donate) {
                donates.append(donateToStr(donate));
            }
            text += donates.join(", ");
        }

        if (!current_pack->extraData.issuesUrl.isEmpty() || !current_pack->extraData.sourceUrl.isEmpty() ||
            !current_pack->extraData.wikiUrl.isEmpty() || !current_pack->extraData.discordUrl.isEmpty()) {
            text += "<br><br>" + tr("External links:") + "<br>";
        }

        if (!current_pack->extraData.issuesUrl.isEmpty())
            text += "- " + tr("Issues: <a href=%1>%1</a>").arg(current_pack->extraData.issuesUrl) + "<br>";
        if (!current_pack->extraData.wikiUrl.isEmpty())
            text += "- " + tr("Wiki: <a href=%1>%1</a>").arg(current_pack->extraData.wikiUrl) + "<br>";
        if (!current_pack->extraData.sourceUrl.isEmpty())
            text += "- " + tr("Source code: <a href=%1>%1</a>").arg(current_pack->extraData.sourceUrl) + "<br>";
        if (!current_pack->extraData.discordUrl.isEmpty())
            text += "- " + tr("Discord: <a href=%1>%1</a>").arg(current_pack->extraData.discordUrl) + "<br>";
    }

    text += "<hr>";

    m_ui->packDescription->setHtml(StringUtils::htmlListPatch(
        text + (current_pack->extraData.body.isEmpty() ? current_pack->description : markdownToHTML(current_pack->extraData.body))));
    m_ui->packDescription->flush();
}

void ResourcePage::refreshVersionLabels()
{
    auto pack = getCurrentPack();
    if (!pack || !pack->versionsLoaded)
        return;
    const auto installed = m_model->getInstalledPackVersion(pack);
    auto* box = m_ui->versionSelectionBox;
    for (int row = 0; row < box->count(); ++row) {
        const int i = box->itemData(row).toInt();
        if (i < 0 || i >= pack->versions.size())
            continue;
        const auto& version = pack->versions[i];
        auto text = version.version;
        if (version.version_type.isValid())
            text += QString(" [%1]").arg(version.version_type.toString());
        if (installed.isValid() && version.fileId == installed)
            text += tr(" [installed]", "Mod version select");
        if (version.is_currently_selected)
            text += tr(" [selected]", "Mod version select");
        box->setItemText(row, text);
    }
}

void ResourcePage::updateSelectionButton()
{
    auto pack = getCurrentPack();
    auto* button = m_ui->resourceSelectionButton;
    const bool valid = isOpened && pack && pack->versionsLoaded && m_selectedVersionIndex >= 0 &&
                       m_selectedVersionIndex < pack->versions.size();
    button->setEnabled(valid);
    if (!valid) {
        button->setText(pack && !pack->versionsLoaded ? tr("Loading versions...") : tr("Cannot select invalid version :("));
        return;
    }
    button->setText(pack->isVersionSelected(m_selectedVersionIndex) ? tr("Deselect %1 for download").arg(resourceString())
                                                                  : tr("Select %1 for download").arg(resourceString()));
    refreshVersionLabels();
}

void ResourcePage::versionListUpdated(const QModelIndex& index)
{
    if (!index.isValid())
        return;
    if (index == m_ui->packView->currentIndex()) {
        auto pack = getCurrentPack();
        auto* box = m_ui->versionSelectionBox;
        box->clear();
        int preferred = -1;
        int selected = -1;
        const auto releaseTypes = ModPlatform::IndexedVersionType::normalizeReleaseTypes(
            Json::toStringList(APPLICATION->settings()->get("ModUpdateReleaseTypes").toString()));
        if (pack) {
            for (int i = 0; i < pack->versions.size(); ++i) {
                const auto& version = pack->versions[i];
                if (!m_model->checkVersionFilters(version))
                    continue;
                if (version.is_currently_selected)
                    selected = box->count();
                if (preferred < 0 && (releaseTypes.isEmpty() || releaseTypes.contains(version.version_type.toString())))
                    preferred = box->count();
                box->addItem(version.version, i);
            }
        }
        if (!box->count())
            box->addItem(tr("No valid version found."), -1);
        box->setCurrentIndex(selected >= 0 ? selected : qMax(0, preferred));
        m_selectedVersionIndex = box->currentData().toInt();
        updateSelectionButton();
    }
    // A background row must be checked against its own versions, not the visible combo.
    if (m_enableQueue.remove(index.row()))
        onResourceToggle(index);
}

void ResourcePage::onSelectionChanged(QModelIndex curr, [[maybe_unused]] QModelIndex prev)
{
    m_selectedVersionIndex = -1;
    m_ui->versionSelectionBox->clear();
    if (!curr.isValid()) {
        m_ui->packDescription->clear();
        updateSelectionButton();
        return;
    }

    auto current_pack = getCurrentPack();

    bool request_load = false;
    if (!current_pack || !current_pack->versionsLoaded) {
        m_ui->resourceSelectionButton->setText(tr("Loading versions..."));
        m_ui->resourceSelectionButton->setEnabled(false);

        request_load = true;
    } else {
        versionListUpdated(curr);
    }

    if (current_pack && !current_pack->extraDataLoaded)
        request_load = true;

    // we are already requesting this
    if (m_enableQueue.contains(curr.row()))
        request_load = false;

    if (request_load)
        m_model->loadEntry(curr);

    updateUi(curr);
}

void ResourcePage::onVersionSelectionChanged(int index)
{
    m_selectedVersionIndex = index < 0 ? -1 : m_ui->versionSelectionBox->itemData(index).toInt();
    qDebug() << "[Select] Version selection changed index=" << index << "selectedVersionIndex=" << m_selectedVersionIndex;
    updateSelectionButton();
}

void ResourcePage::addResourceToDialog(ModPlatform::IndexedPack::Ptr pack, ModPlatform::IndexedVersion& version)
{
    m_parentDialog->addResource(pack, version);
}

void ResourcePage::removeResourceFromDialog(const QString& pack_name)
{
    m_parentDialog->removeResource(pack_name);
}

void ResourcePage::addResourceToPage(ModPlatform::IndexedPack::Ptr pack, ModPlatform::IndexedVersion& ver,
                                     ResourceFolderModel* base_model, const QString& reason, const QString& dependentOn)
{
    bool is_indexed = !APPLICATION->settings()->get("ModMetadataDisabled").toBool();
    m_model->addPack(pack, ver, base_model, is_indexed, reason, dependentOn);
}

void ResourcePage::modelReset()
{
    m_enableQueue.clear();
    onSelectionChanged({}, {});
}

void ResourcePage::removeResourceFromPage(const QString& name)
{
    m_model->removePack(name);
    if (auto pack = getCurrentPack(); pack && pack->name == name)
        updateSelectionButton();
}

void ResourcePage::onResourceSelected()
{
    if (m_selectedVersionIndex < 0)
        return;

    auto current_pack = getCurrentPack();
    if (!current_pack || !current_pack->versionsLoaded || m_selectedVersionIndex >= current_pack->versions.size())
        return;

    auto& version = current_pack->versions[m_selectedVersionIndex];
    Q_ASSERT(!version.downloadUrl.isNull());
    qDebug() << "[Select] onResourceSelected pack=" << current_pack->name << "versionIdx=" << m_selectedVersionIndex
             << "version=" << version.version;
    if (version.is_currently_selected)
        removeResourceFromDialog(current_pack->name);
    else
        addResourceToDialog(current_pack, version);

    // Save the modified pack (and prevent warning in release build)
    [[maybe_unused]] bool set = setCurrentPack(current_pack);
    Q_ASSERT(set);

    updateSelectionButton();

    /* Force redraw on the resource list when the selection changes */
    m_ui->packView->repaint();
}

void ResourcePage::onResourceToggle(const QModelIndex& index)
{
    // Prevent recursion
    static bool isRunning = false;
    if (isRunning)
        return;
    isRunning = true;

    const bool isSelected = index == m_ui->packView->currentIndex();
    auto pack = m_model->data(index, Qt::UserRole).value<ModPlatform::IndexedPack::Ptr>();

    if (!pack) {
        qDebug() << "[Toggle] Invalid pack at row" << index.row();
        isRunning = false;
        return;
    }

    qDebug() << "[Toggle] row=" << index.row() << "isSelected=" << isSelected << "versionsLoaded=" << pack->versionsLoaded
             << "pack=" << pack->name;
    if (pack->versionsLoaded) {
        if (pack->isAnyVersionSelected())
            removeResourceFromDialog(pack->name);
        else {
            ModPlatform::IndexedVersion* chosen = nullptr;
            int chosenIndex = -1;
            if (isSelected && m_selectedVersionIndex >= 0 && m_selectedVersionIndex < pack->versions.size()) {
                auto& v = pack->versions[m_selectedVersionIndex];
                if (m_model->checkVersionFilters(v))
                    { chosen = &v; chosenIndex = m_selectedVersionIndex; }
            }
            if (!chosen) {
                const auto releaseTypes = ModPlatform::IndexedVersionType::normalizeReleaseTypes(
                    Json::toStringList(APPLICATION->settings()->get("ModUpdateReleaseTypes").toString()));
                auto it = std::find_if(pack->versions.begin(), pack->versions.end(), [this, &releaseTypes](const ModPlatform::IndexedVersion& version) {
                    return m_model->checkVersionFilters(version) &&
                           (releaseTypes.isEmpty() || releaseTypes.contains(version.version_type.toString()));
                });
                if (it == pack->versions.end())
                    it = std::find_if(pack->versions.begin(), pack->versions.end(), [this](const ModPlatform::IndexedVersion& version) {
                        return m_model->checkVersionFilters(version);
                    });
                if (it != pack->versions.end())
                    { chosen = &(*it); chosenIndex = static_cast<int>(std::distance(pack->versions.begin(), it)); }
            }

            if (!chosen) {
                auto errorMessage = new QMessageBox(
                    QMessageBox::Warning, tr("No versions available"),
                    tr("No versions for '%1' are available.\nThe author likely blocked third-party launchers.").arg(pack->name),
                    QMessageBox::Ok, this);

                errorMessage->open();
            } else {
                qDebug() << "[Toggle] Choosing version" << chosen->version << "idx=" << chosenIndex << "for pack" << pack->name;
                addResourceToDialog(pack, *chosen);
                if (chosenIndex >= 0) {
                    pack->selectVersion(chosenIndex);
                }
            }
        }

        if (isSelected)
            updateSelectionButton();

        // force update
        QVariant variant;
        variant.setValue(pack);
        m_model->setData(index, variant, Qt::UserRole);
        qDebug() << "[Toggle] Data updated for pack" << pack->name << "selected=" << pack->isAnyVersionSelected();
    } else {
        // the model is just 1 dimensional so this is fine
        m_enableQueue.insert(index.row());
        qDebug() << "[Toggle] Queued row for enabling (loadEntry) row=" << index.row();

        // we can't be sure that this hasn't already been requested...
        // but this does the job well enough and there's not much point preventing edgecases
        if (!isSelected)
            m_model->loadEntry(index);
    }
    isRunning = false;
}

void ResourcePage::openUrl(QUrl url)
{
    if (url.scheme().isEmpty()) {
        const auto query = url.query(QUrl::FullyDecoded);
        if (query.startsWith("remoteUrl="))
            url = QUrl::fromPercentEncoding(query.mid(10).toUtf8());
    }
    // do not allow other url schemes for security reasons
    if (!url.isValid() || url.host().isEmpty() || !(url.scheme() == "http" || url.scheme() == "https")) {
        qWarning() << "Unsupported scheme" << url.scheme();
        return;
    }

    // detect URLs and search instead

    const QString address = url.host() + url.path();
    QRegularExpressionMatch match;
    QString page;

    auto handlers = urlHandlers();
    for (auto it = handlers.constKeyValueBegin(); it != handlers.constKeyValueEnd(); it++) {
        auto&& [regex, candidate] = *it;
        if (match = QRegularExpression(regex).match(address); match.hasMatch()) {
            page = candidate;
            break;
        }
    }

    if (!page.isNull() && !m_doNotJumpToMod) {
        const QString slug = match.captured(1);

        // ensure the user isn't opening the same mod
        if (auto current_pack = getCurrentPack(); current_pack && (page != id() || slug != current_pack->slug) &&
            m_parentDialog->selectPage(page)) {

            auto newPage = m_parentDialog->selectedPage();
            if (!newPage || newPage->id() != page) {
                QDesktopServices::openUrl(url);
                return;
            }
            newPage->m_searchTimer.stop();

            QLineEdit* searchEdit = newPage->m_ui->searchEdit;
            auto model = newPage->m_model;
            QListView* view = newPage->m_ui->packView;

            auto jump = [url, slug, model, view, searchEdit] {
                if (searchEdit->text() != slug)
                    return;
                for (int row = 0; row < model->rowCount({}); row++) {
                    const QModelIndex index = model->index(row);
                    const auto pack = model->data(index, Qt::UserRole).value<ModPlatform::IndexedPack::Ptr>();

                    if (pack && pack->slug == slug) {
                        view->setCurrentIndex(index);
                        return;
                    }
                }

                // The final fallback.
                QDesktopServices::openUrl(url);
            };

            searchEdit->setText(slug);
            newPage->triggerSearch();

            if (model->hasActiveSearchJob())
                connect(model->activeSearchJob().get(), &Task::finished, newPage, jump);
            else
                jump();

            return;
        }
    }

    // open in the user's web browser
    QDesktopServices::openUrl(url);
}

void ResourcePage::openProject(QVariant projectID)
{
    m_ui->sortByBox->hide();
    m_ui->searchEdit->hide();
    m_ui->resourceFilterButton->hide();
    m_ui->packView->hide();
    m_ui->resourceSelectionButton->hide();
    m_doNotJumpToMod = true;

    auto buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    auto okBtn = buttonBox->button(QDialogButtonBox::Ok);
    okBtn->setDefault(true);
    okBtn->setAutoDefault(true);
    okBtn->setText(tr("Reinstall"));
    okBtn->setShortcut(tr("Ctrl+Return"));
    okBtn->setEnabled(false);

    auto cancelBtn = buttonBox->button(QDialogButtonBox::Cancel);
    cancelBtn->setDefault(false);
    cancelBtn->setAutoDefault(false);
    cancelBtn->setText(tr("Cancel"));

    connect(okBtn, &QPushButton::clicked, this, [this] {
        onResourceSelected();
        m_parentDialog->accept();
    });

    connect(cancelBtn, &QPushButton::clicked, m_parentDialog, &ResourceDownloadDialog::reject);
    m_ui->gridLayout_4->addWidget(buttonBox, 1, 2);

    connect(m_ui->versionSelectionBox, &QComboBox::currentIndexChanged, this,
            [this, okBtn](int index) { okBtn->setEnabled(index >= 0 && m_ui->versionSelectionBox->itemData(index).toInt() >= 0); });

    auto jump = [this] {
        if (m_model->rowCount({}) > 0) {
            m_ui->packView->setCurrentIndex(m_model->index(0));
            return;
        }
        m_ui->packDescription->setText(tr("The resource was not found"));
    };

    m_ui->searchEdit->setText("#" + projectID.toString());
    triggerSearch();

    if (m_model->hasActiveSearchJob())
        connect(m_model->activeSearchJob().get(), &Task::finished, this, jump);
    else
        jump();
}
}  // namespace ResourceDownload
