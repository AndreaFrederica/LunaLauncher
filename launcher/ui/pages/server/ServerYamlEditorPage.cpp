// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
*/
#include "ServerYamlEditorPage.h"
#include <QVBoxLayout>
#include <QLabel>
#include <QTextDocument>
#include <QMessageBox>
#include <QFont>

ServerYamlEditorPage::ServerYamlEditorPage(ServerInstance *instance, FileType type, QWidget *parent)
    : QWidget(parent), m_instance(instance), m_fileType(type)
{
    auto layout = new QVBoxLayout(this);

    QString fileName = (type == Bukkit) ? "bukkit.yml" : "spigot.yml";
    QString description = (type == Bukkit)
        ? tr("Edit Bukkit configuration. This file controls core server features like spawn limits, chunk garbage collection, and tick rates.")
        : tr("Edit Spigot configuration. This file controls Spigot-specific optimizations, entity activation ranges, and world settings.");

    auto infoLabel = new QLabel(description, this);
    infoLabel->setWordWrap(true);
    layout->addWidget(infoLabel);

    m_editor = new QPlainTextEdit(this);
    QFont font("Monospace");
    font.setStyleHint(QFont::TypeWriter);
    m_editor->setFont(font);
    m_editor->setTabStopDistance(40);
    layout->addWidget(m_editor);
}

ServerYamlEditorPage::~ServerYamlEditorPage() {}

QString ServerYamlEditorPage::displayName() const
{
    return (m_fileType == Bukkit) ? tr("Bukkit Config") : tr("Spigot Config");
}

QIcon ServerYamlEditorPage::icon() const { return QIcon::fromTheme("settings"); }

QString ServerYamlEditorPage::id() const
{
    return (m_fileType == Bukkit) ? "server-bukkit" : "server-spigot";
}

QString ServerYamlEditorPage::helpPage() const
{
    return (m_fileType == Bukkit) ? "Bukkit-Configuration" : "Spigot-Configuration";
}

bool ServerYamlEditorPage::shouldDisplay() const { return true; }

void ServerYamlEditorPage::openedImpl()
{
    loadFile();
}

QString ServerYamlEditorPage::getFilePath() const
{
    QString fileName = (m_fileType == Bukkit) ? "bukkit.yml" : "spigot.yml";
    return m_instance->instanceRoot() + "/" + fileName;
}

void ServerYamlEditorPage::loadFile()
{
    if (m_editor->document()->isModified()) return;
    const bool loaded = m_file.load(getFilePath());
    m_editor->setReadOnly(!loaded);
    m_editor->setPlaceholderText(loaded ? tr("Enter YAML to create or edit this configuration.") : tr("Cannot read this configuration."));
    m_editor->setPlainText(loaded ? QString::fromUtf8(m_file.bytes()) : QString());
    m_originalText = m_editor->toPlainText();
    m_editor->document()->setModified(false);
}

bool ServerYamlEditorPage::apply()
{
    const auto text = m_editor->toPlainText();
    if (text == m_originalText || m_editor->isReadOnly()) return true;
    auto bytes = text.toUtf8();
    if (m_file.bytes().contains("\r\n")) bytes.replace("\n", "\r\n");
    if (m_file.bytes().startsWith("\xef\xbb\xbf")) bytes.prepend("\xef\xbb\xbf");
    if (!m_file.save(getFilePath(), bytes)) {
        QMessageBox::critical(this, tr("Error"), tr("Cannot save %1. Check for external changes or write errors.").arg(getFilePath()));
        return false;
    }
    m_originalText = text;
    m_editor->document()->setModified(false);
    return true;
}
