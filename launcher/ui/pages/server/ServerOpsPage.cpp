// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
*/
#include "ServerOpsPage.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QInputDialog>
#include <QMessageBox>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>

ServerOpsPage::ServerOpsPage(ServerInstance *instance, QWidget *parent)
    : QWidget(parent), m_instance(instance)
{
    auto layout = new QVBoxLayout(this);

    auto infoLabel = new QLabel(tr("Manage server operators (ops). Operators have all permissions on the server."), this);
    infoLabel->setWordWrap(true);
    layout->addWidget(infoLabel);

    m_opsList = new QListWidget(this);
    layout->addWidget(m_opsList);

    auto buttonLayout = new QHBoxLayout();
    m_addButton = new QPushButton(tr("Add Operator"), this);
    m_removeButton = new QPushButton(tr("Remove Selected"), this);

    buttonLayout->addWidget(m_addButton);
    buttonLayout->addWidget(m_removeButton);
    buttonLayout->addStretch();

    layout->addLayout(buttonLayout);

    connect(m_addButton, &QPushButton::clicked, this, &ServerOpsPage::addOp);
    connect(m_removeButton, &QPushButton::clicked, this, &ServerOpsPage::removeOp);
}

ServerOpsPage::~ServerOpsPage() {}

QString ServerOpsPage::displayName() const { return tr("Operators"); }
QIcon ServerOpsPage::icon() const
{
    auto icon = QIcon::fromTheme("user-admin");
    if (icon.isNull())
        icon = QIcon::fromTheme("accounts");
    return icon;
}
QString ServerOpsPage::id() const { return "server-ops"; }
QString ServerOpsPage::helpPage() const { return "Server-Operators"; }
bool ServerOpsPage::shouldDisplay() const { return true; }

void ServerOpsPage::openedImpl()
{
    loadOps();
}

void ServerOpsPage::loadOps()
{
    if (m_dirty) return;
    const bool loaded = m_file.loadList(m_instance->instanceRoot() + "/ops.json", m_opsList, "name");
    m_addButton->setEnabled(loaded);
    m_removeButton->setEnabled(loaded);
    if (!loaded)
        QMessageBox::warning(this, tr("Error"), tr("Cannot read the server list: %1").arg(m_instance->instanceRoot() + "/ops.json"));
}

void ServerOpsPage::addOp()
{
    bool ok;
    QString playerName = QInputDialog::getText(this, tr("Add Operator"),
                                               tr("Enter player name:"), QLineEdit::Normal,
                                               "", &ok);
    if (ok && !playerName.isEmpty()) {
        // Check if already exists
        for (int i = 0; i < m_opsList->count(); ++i) {
            if (m_opsList->item(i)->text() == playerName) {
                QMessageBox::warning(this, tr("Warning"), tr("Player already in operators list."));
                return;
            }
        }
        m_opsList->addItem(playerName);
        m_dirty = true;
    }
}

void ServerOpsPage::removeOp()
{
    auto selected = m_opsList->selectedItems();
    if (selected.isEmpty()) {
        QMessageBox::information(this, tr("Info"), tr("Please select an operator to remove."));
        return;
    }

    for (auto item : selected) {
        delete item;
        m_dirty = true;
    }
}

bool ServerOpsPage::apply()
{
    return !m_dirty || saveOps();
}

bool ServerOpsPage::saveOps()
{
    QJsonArray opsArray;

    for (int i = 0; i < m_opsList->count(); ++i) {
        QString playerName = m_opsList->item(i)->text();
        auto op = m_opsList->item(i)->data(Qt::UserRole).value<QJsonObject>();
        if (op.isEmpty()) {
            op["name"] = playerName;
            op["uuid"] = "00000000-0000-0000-0000-000000000000";
            op["level"] = 4;
            op["bypassesPlayerLimit"] = false;
        }
        opsArray.append(op);
    }

    if (!m_file.saveList(m_instance->instanceRoot() + "/ops.json", m_opsList, opsArray)) {
        QMessageBox::critical(this, tr("Error"), tr("Cannot save %1. Check for external changes or write errors.").arg(m_instance->instanceRoot() + "/ops.json"));
        return false;
    }
    m_dirty = false;
    return true;
}
