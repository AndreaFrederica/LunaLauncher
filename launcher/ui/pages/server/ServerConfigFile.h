// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QListWidget>

// PageContainer applies even unopened pages. Keep the exact bytes read by
// the editor and refuse to replace a server-side change observed since then.
class ServerConfigFile {
    QByteArray m_original;
    bool m_exists = false;
    bool m_loaded = false;

public:
    bool load(const QString& path)
    {
        m_loaded = false;
        QFile file(path);
        m_exists = file.exists();
        m_original.clear();
        if (m_exists) {
            if (!file.open(QIODevice::ReadOnly)) return false;
            m_original = file.readAll();
            if (file.error() != QFileDevice::NoError) return false;
        }
        m_loaded = true;
        return true;
    }

    const QByteArray& bytes() const { return m_original; }

    bool save(const QString& path, const QByteArray& data)
    {
        ServerConfigFile current;
        if (!m_loaded || !current.load(path) || current.m_exists != m_exists || current.m_original != m_original)
            return false;
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
            return false;
        m_exists = true;
        m_original = data;
        return true;
    }

    bool loadList(const QString& path, QListWidget* list, const QString& key)
    {
        list->clear();
        if (!load(path)) return false;
        if (!m_exists) return true;
        const auto doc = QJsonDocument::fromJson(m_original);
        if (!doc.isArray()) return false;
        const auto entries = doc.array();
        for (const auto& entry : entries) {
            const auto object = entry.toObject();
            const auto label = object.value(key).toString();
            if (label.isEmpty()) {
                list->clear();
                return false;
            }
            auto* item = new QListWidgetItem(label, list);
            item->setData(Qt::UserRole, QVariant::fromValue(object));
        }
        return true;
    }

    bool saveList(const QString& path, QListWidget* list, const QJsonArray& entries)
    {
        if (!save(path, QJsonDocument(entries).toJson())) return false;
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setData(Qt::UserRole, QVariant::fromValue(entries.at(i).toObject()));
        return true;
    }
};
