// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *  Copyright (C) 2023 TheKodeToad <TheKodeToad@proton.me>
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

#include "InstanceWindow.h"
#include "ClassicInstanceAccess.h"
#include <QAbstractButton>
#include <QComboBox>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScopedValueRollback>
#include <QTextEdit>
#include <QTreeWidget>
#include "Application.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>

#include "ui/widgets/PageContainer.h"

#include "InstancePageProvider.h"

#include "icons/IconList.h"

namespace {
// Compare editor values, not focus, enabled state, current tab or undo history.
// Include spin-box line edits and an in-progress environment variable editor.
QVariantList editorValues(BasePage* page)
{
    auto* form = dynamic_cast<QWidget*>(page);
    QVariantList values;
    for (auto* edit : form->findChildren<QLineEdit*>()) values << edit->text();
    for (auto* edit : form->findChildren<QPlainTextEdit*>()) values << edit->toPlainText();
    for (auto* edit : form->findChildren<QTextEdit*>()) values << edit->toPlainText();
    for (auto* box : form->findChildren<QGroupBox*>())
        if (box->isCheckable()) values << box->isChecked();
    for (auto* button : form->findChildren<QAbstractButton*>())
        if (button->isCheckable()) values << button->isChecked();
    for (auto* combo : form->findChildren<QComboBox*>()) values << combo->currentIndex();
    for (auto* tree : form->findChildren<QTreeWidget*>()) {
        for (int row = 0; row < tree->topLevelItemCount(); ++row)
            for (int col = 0; col < tree->columnCount(); ++col)
                values << tree->topLevelItem(row)->text(col);
    }
    return values;
}
}  // namespace

InstanceWindow::InstanceWindow(BaseInstance* instance, QWidget* parent) : QMainWindow(parent), m_instance(instance)
{
    setAttribute(Qt::WA_DeleteOnClose);

    auto icon = APPLICATION->icons()->getInstanceIcon(m_instance);
    QString windowTitle = tr("Console window for ") + m_instance->name();

    // Set window properties
    {
        setWindowIcon(icon);
        setWindowTitle(windowTitle);
    }

    // Add page container
    {
        auto provider = std::make_shared<InstancePageProvider>(m_instance);
        m_container = new PageContainer(provider.get(), "console", this);
        m_container->setParentContainer(this);
        setCentralWidget(m_container);
        setContentsMargins(0, 0, 0, 0);
    }

    // Add custom buttons to the page container layout.
    {
        auto horizontalLayout = new QHBoxLayout(this);
        horizontalLayout->setObjectName(QStringLiteral("horizontalLayout"));
        horizontalLayout->setContentsMargins(0, 0, 6, 6);

        auto btnHelp = new QPushButton(this);
        btnHelp->setText(tr("Help"));
        horizontalLayout->addWidget(btnHelp);
        connect(btnHelp, &QPushButton::clicked, m_container, &PageContainer::help);

        m_notice = new QLabel(this);
        m_notice->setObjectName(QStringLiteral("instanceCollaborationNotice"));
        m_notice->setWordWrap(true);
        m_notice->setTextFormat(Qt::PlainText);
        horizontalLayout->addWidget(m_notice, 1);
        m_reload = new QPushButton(tr("Reload"), this);
        m_overwrite = new QPushButton(tr("Keep mine"), this);
        horizontalLayout->addWidget(m_reload);
        horizontalLayout->addWidget(m_overwrite);
        connect(m_reload, &QPushButton::clicked, this, [this] {
            const auto revision = m_revision;
            if (QMessageBox::question(this, tr("Reload changes"), tr("Discard your edits on the conflicting pages and reload them?"),
                                      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes ||
                revision != m_revision || m_doNotSave) return;
            const auto conflicts = m_conflicts;
            for (auto* page : conflicts) reloadEditor(page);
            updateAccess();
        });
        connect(m_overwrite, &QPushButton::clicked, this, [this] {
            const auto revision = m_revision;
            if (QMessageBox::warning(this, tr("Overwrite external changes"),
                                     tr("Save your versions of the conflicting pages, replacing external changes on those pages?"),
                                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes ||
                revision != m_revision || m_doNotSave || ClassicInstanceAccess::locked(instanceId())) return;
            QScopedValueRollback<bool> applying(m_applying, true);
            const auto conflicts = m_conflicts;
            for (auto* page : conflicts) {
                if (ClassicInstanceAccess::locked(instanceId())) break;
                if (auto* form = dynamic_cast<InstanceSettingsPage*>(page)) form->setConflict(false);
                if (!page->apply()) break;
                if (m_loaded.contains(page)) m_loaded[page] = editorValues(page);
                m_conflicts.remove(page);
            }
            updateAccess();
        });

        auto spacer = new QSpacerItem(40, 20, QSizePolicy::Expanding, QSizePolicy::Minimum);
        horizontalLayout->addSpacerItem(spacer);

        m_launchButton = new QToolButton(this);
        m_launchButton->setText(tr("&Launch"));
        m_launchButton->setToolTip(tr("Launch the instance"));
        m_launchButton->setPopupMode(QToolButton::MenuButtonPopup);
        m_launchButton->setMinimumWidth(80);  // HACK!!
        horizontalLayout->addWidget(m_launchButton);
        connect(m_launchButton, &QToolButton::clicked, this, [this] {
            if (m_conflicts.isEmpty() && !ClassicInstanceAccess::locked(instanceId())) APPLICATION->launch(m_instance);
        });

        m_killButton = new QPushButton(this);
        m_killButton->setText(tr("&Kill"));
        m_killButton->setToolTip(tr("Kill the running instance"));
        m_killButton->setShortcut(QKeySequence(tr("Ctrl+K")));
        horizontalLayout->addWidget(m_killButton);
        connect(m_killButton, &QPushButton::clicked, this, [this] { APPLICATION->kill(m_instance); });

        updateButtons();

        m_closeButton = new QPushButton(this);
        m_closeButton->setText(tr("Close"));
        horizontalLayout->addWidget(m_closeButton);
        connect(m_closeButton, &QPushButton::clicked, this, &QMainWindow::close);

        m_container->addButtons(horizontalLayout);

        connect(m_instance, &BaseInstance::profilerChanged, this, &InstanceWindow::updateButtons);
        connect(APPLICATION, &Application::globalSettingsApplied, this, &InstanceWindow::updateButtons);
    }

    // restore window state
    {
        auto base64State = APPLICATION->settings()->get("ConsoleWindowState").toString().toUtf8();
        restoreState(QByteArray::fromBase64(base64State));
        auto base64Geometry = APPLICATION->settings()->get("ConsoleWindowGeometry").toString().toUtf8();
        restoreGeometry(QByteArray::fromBase64(base64Geometry));
    }

    // set up instance and launch process recognition
    {
        auto launchTask = m_instance->getLaunchTask();
        instanceLaunchTaskChanged(launchTask);
        connect(m_instance, &BaseInstance::launchTaskChanged, this, &InstanceWindow::instanceLaunchTaskChanged);
        connect(m_instance, &BaseInstance::runningStatusChanged, this, &InstanceWindow::runningStateChanged);
    }

    // set up instance destruction detection
    {
        connect(m_instance, &BaseInstance::statusChanged, this, &InstanceWindow::on_instanceStatusChanged);
    }

    // add ourself as the modpack page's instance window
    {
        auto page = m_container->getPage("managed_pack");
        if (page) {
            static_cast<ManagedPackPage*>(page)->setInstanceWindow(this);
        }
    }

    auto& collaboration = InstanceCollaboration::instance();
    collaboration.observe();
    for (auto* page : m_container->getPages()) {
        if (dynamic_cast<InstanceSettingsPage*>(page) || dynamic_cast<NotesPage*>(page) ||
            dynamic_cast<ServerSettingsPage*>(page) || dynamic_cast<ServerJavaPage*>(page) || dynamic_cast<ServerModLoaderPage*>(page))
            m_loaded.insert(page, editorValues(page));
    }
    connect(&collaboration, &InstanceCollaboration::changed, this,
            [this](const QString& id, const QStringList& fields, qint64 revision) {
                if (m_doNotSave) return;
                if (id.isEmpty() && (fields.contains("all") || fields.contains("storeAccess"))) updateAccess();
                if (id.isEmpty() || id != instanceId()) return;
                m_revision = revision;
                if (fields.contains("lock")) updateAccess();
                if (fields.contains("name")) setWindowTitle(tr("Console window for ") + m_instance->name());
                if (fields.contains("iconKey")) setWindowIcon(APPLICATION->icons()->getInstanceIcon(m_instance));
                if (!m_applying) syncEditors(fields);
            });
    for (auto* java : m_container->findChildren<JavaSettingsWidget*>()) {
        connect(java, &JavaSettingsWidget::inheritedHeapChanged, this, [this] {
            if (!m_doNotSave && !m_applying) syncEditors({ "setting:OverrideMemory" });
        });
    }
    connect(APPLICATION, &Application::globalSettingsAboutToOpen, this, [this] {
        auto* page = m_container->getPage("settings");
        if (!page || m_doNotSave || m_conflicts.contains(page) || ClassicInstanceAccess::locked(instanceId())) return;
        QScopedValueRollback<bool> applying(m_applying, true);
        if (editorValues(page) != m_loaded.value(page) && page->apply()) m_loaded[page] = editorValues(page);
    });
    connect(APPLICATION, &Application::globalSettingsApplied, this, [this] {
        if (m_doNotSave) return;
        updateAccess();
        syncEditors({ "settings" });
    });
    updateAccess();
    show();
}

void InstanceWindow::reloadEditor(BasePage* page)
{
    QScopedValueRollback<bool> applying(m_applying, true);
    if (auto* settings = dynamic_cast<InstanceSettingsPage*>(page)) settings->loadSettings();
    else if (auto* notes = dynamic_cast<NotesPage*>(page)) notes->reloadNotes();
    else if (auto* server = dynamic_cast<ServerSettingsPage*>(page)) server->load();
    else if (auto* java = dynamic_cast<ServerJavaPage*>(page)) java->load();
    else if (auto* loader = dynamic_cast<ServerModLoaderPage*>(page)) loader->load();
    else if (auto* servers = dynamic_cast<ServersPage*>(page)) servers->reloadServers();
    if (m_loaded.contains(page)) m_loaded[page] = editorValues(page);
    m_conflicts.remove(page);
}

void InstanceWindow::syncEditors(const QStringList& fields)
{
    const bool all = fields.contains("all") || fields.isEmpty();
    const bool notes = all || fields.contains("notes");
    // Metadata changes also carry the aggregate "settings" field.
    bool settings = all || (fields.contains("settings") && !notes && !fields.contains("name") && !fields.contains("iconKey"));
    bool specific = false;
    bool server = false;
    bool loader = false;
    bool java = false;
    for (const auto& field : fields) {
        if (!field.startsWith("setting:")) continue;
        const auto key = field.mid(8);
        if (key == "lastLaunchTime" || key == "totalTimePlayed" || key == "lastTimePlayed" || key == "shortcuts" ||
            key == "Profiler" || key == "linkedInstances" || key.startsWith("ManagedPack")) {
            if (!specific && !all) settings = false;
            continue;
        }
        settings = specific = true;
        if (key == "ServerModLoaderType" || key == "ServerPluginLoaderType" || key == "ServerMinecraftVersion") loader = true;
        else if (key == "ExecutablePath" || key == "Arguments" || key == "WorkingDir" || key == "StopCommand" ||
                 key == "AuthlibInjectorEnabled" || key == "AuthlibInjectorApiUrl") server = true;
        else java = true;
    }
    if (!notes && !settings) return;
    const auto previous = m_conflicts;
    for (auto* page : m_loaded.keys()) {
        if (dynamic_cast<NotesPage*>(page) ? !notes : !settings) continue;
        if (specific && !all) {
            if (!loader && dynamic_cast<ServerModLoaderPage*>(page)) continue;
            if (!server && dynamic_cast<ServerSettingsPage*>(page)) continue;
            if (!java && dynamic_cast<ServerJavaPage*>(page)) continue;
        }
        if (auto* form = dynamic_cast<InstanceSettingsPage*>(page); form && form->writingSettings()) continue;
        if (editorValues(page) == m_loaded.value(page)) reloadEditor(page);
        else m_conflicts.insert(page);
    }
    if (previous != m_conflicts) updateAccess();
}

bool InstanceWindow::hasDrafts() const
{
    for (auto it = m_loaded.cbegin(); it != m_loaded.cend(); ++it)
        if (editorValues(it.key()) != it.value()) return true;
    return false;
}

void InstanceWindow::updateAccess()
{
    const bool locked = ClassicInstanceAccess::locked(instanceId());
    for (auto* page : m_container->getPages()) {
        auto* widget = dynamic_cast<QWidget*>(page);
        // servers.dat has a five-second delayed writer outside the usual apply path.
        if (auto* servers = dynamic_cast<ServersPage*>(page); locked && servers && servers->pausePendingSave())
            m_conflicts.insert(page);
        if (auto* form = dynamic_cast<InstanceSettingsPage*>(page)) form->setConflict(m_conflicts.contains(page));
        if (!widget || page->id() == "console") continue;
        if (locked || m_conflicts.contains(page)) {
            if (!widget->testAttribute(Qt::WA_ForceDisabled)) {
                m_disabledByAccess.insert(page);
                widget->setEnabled(false);
            }
        } else if (m_disabledByAccess.remove(page)) {
            widget->setEnabled(true);
        }
    }
    QStringList names;
    for (auto* page : m_conflicts) names << page->displayName();
    QStringList notices;
    if (ClassicInstanceAccess::readOnly(instanceId()))
        notices << tr("The instance directory is read-only. Editing and launching are disabled.");
    else if (locked)
        notices << tr("Locked by another session. Editing is disabled.");
    if (!names.isEmpty()) notices << tr("External changes conflict with your unsaved edits: %1.").arg(names.join(", "));
    m_notice->setText(notices.join(' '));
    m_notice->setVisible(!notices.isEmpty());
    m_reload->setVisible(!names.isEmpty());
    m_overwrite->setVisible(!names.isEmpty());
    m_overwrite->setEnabled(!locked);
    updateButtons();
}

void InstanceWindow::on_instanceStatusChanged(BaseInstance::Status, BaseInstance::Status newStatus)
{
    if (newStatus == BaseInstance::Status::Gone) {
        m_doNotSave = true;
        close();
    }
}

void InstanceWindow::updateButtons()
{
    const bool writable = !ClassicInstanceAccess::locked(instanceId()) && m_conflicts.isEmpty();
    m_launchButton->setEnabled(writable && m_instance->canLaunch());
    m_killButton->setEnabled(m_instance->isRunning());

    QMenu* launchMenu = m_launchButton->menu();
    if (launchMenu)
        launchMenu->clear();
    else
        launchMenu = new QMenu(this);
    if (writable) ClassicInstanceAccess::populateLaunchMenu(launchMenu, m_instance);
    m_launchButton->setMenu(launchMenu);
}

void InstanceWindow::instanceLaunchTaskChanged(LaunchTask* proc)
{
    m_proc = proc;
}

void InstanceWindow::runningStateChanged(bool running)
{
    updateButtons();
    m_container->refreshContainer();
    if (running) {
        selectPage("log");
    }
}

void InstanceWindow::closeEvent(QCloseEvent* event)
{
    if (!m_doNotSave && !savePages(true)) {
        event->ignore();
        return;
    }

    APPLICATION->settings()->set("ConsoleWindowState", QString::fromUtf8(saveState().toBase64()));
    APPLICATION->settings()->set("ConsoleWindowGeometry", QString::fromUtf8(saveGeometry().toBase64()));
    emit isClosing();
    event->accept();
}

bool InstanceWindow::saveAll()
{
    return savePages(false);
}

bool InstanceWindow::savePages(bool closing)
{
    if (m_doNotSave || m_applying) return false;
    if (ClassicInstanceAccess::locked(instanceId()) || !m_conflicts.isEmpty()) {
        if (!closing) return false;
        if (!hasDrafts() && m_conflicts.isEmpty()) return true;
        return QMessageBox::warning(this, tr("Unsaved changes"), tr("Changes cannot be saved. Close and discard your edits?"),
                                    QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
    }
    QScopedValueRollback<bool> applying(m_applying, true);
    // Preserve PageContainer order and close semantics, but never write a
    // clean form back over values received from another session.
    for (auto* page : m_container->getPages()) {
        if (m_doNotSave || ClassicInstanceAccess::locked(instanceId())) return false;
        if (m_loaded.contains(page) && editorValues(page) == m_loaded.value(page)) continue;
        if (!page->apply()) return false;
        if (m_loaded.contains(page)) m_loaded[page] = editorValues(page);
    }
    if (closing && selectedPage()) selectedPage()->closed();
    return true;
}

QString InstanceWindow::instanceId()
{
    return m_instance->id();
}

bool InstanceWindow::selectPage(QString pageId)
{
    return m_container->selectPage(pageId);
}

void InstanceWindow::refreshContainer()
{
    m_container->refreshContainer();
}

BasePage* InstanceWindow::selectedPage() const
{
    return m_container->selectedPage();
}

bool InstanceWindow::requestClose()
{
    return close();
}
