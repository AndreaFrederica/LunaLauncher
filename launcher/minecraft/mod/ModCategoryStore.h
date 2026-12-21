// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QString>
#include <QStringList>

/// Logical mod category assignments stored in `<mods>/.index/luna-categories.json`.
/// Keeps the physical `mods/` directory flat so Minecraft mod loaders remain unaffected.
class ModCategoryStore {
   public:
    static QString filePath(const QDir& modsDir) { return modsDir.filePath(QStringLiteral(".index/luna-categories.json")); }

    static QString normalizeKey(const QString& fileName)
    {
        QString key = QFileInfo(fileName.trimmed()).fileName();
        if (key.endsWith(QStringLiteral(".disabled"), Qt::CaseInsensitive))
            key.chop(9);
        return key;
    }

    bool load(const QDir& modsDir)
    {
        m_categories.clear();
        m_assignments.clear();

        QFile file(filePath(modsDir));
        if (!file.exists())
            return true;
        if (!file.open(QIODevice::ReadOnly))
            return false;

        QJsonParseError parseError{};
        const auto doc = QJsonDocument::fromJson(file.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject())
            return false;

        const auto obj = doc.object();
        for (const auto& val : obj.value(QStringLiteral("categories")).toArray()) {
            const QString cat = val.toString().trimmed();
            if (!cat.isEmpty() && !m_categories.contains(cat))
                m_categories.append(cat);
        }
        const auto assignObj = obj.value(QStringLiteral("assignments")).toObject();
        for (auto it = assignObj.constBegin(); it != assignObj.constEnd(); ++it) {
            const QString key = normalizeKey(it.key());
            const QString cat = it.value().toString().trimmed();
            if (key.isEmpty() || cat.isEmpty())
                continue;
            m_assignments.insert(key, cat);
            if (!m_categories.contains(cat))
                m_categories.append(cat);
        }
        return true;
    }

    bool save(const QDir& modsDir) const
    {
        if (!modsDir.mkpath(QStringLiteral(".index")))
            return false;
        QSaveFile file(filePath(modsDir));
        if (!file.open(QIODevice::WriteOnly))
            return false;
        const QByteArray payload = QJsonDocument(toJson()).toJson(QJsonDocument::Indented);
        if (file.write(payload) != payload.size())
            return false;
        return file.commit();
    }

    QStringList categories() const { return m_categories; }

    QString categoryFor(const QString& fileName) const
    {
        const QString key = normalizeKey(fileName);
        return key.isEmpty() ? QString() : m_assignments.value(key);
    }

    void addCategory(const QString& category)
    {
        const QString trimmed = category.trimmed();
        if (!trimmed.isEmpty() && !m_categories.contains(trimmed))
            m_categories.append(trimmed);
    }

    void setCategory(const QStringList& fileNames, const QString& category)
    {
        const QString trimmed = category.trimmed();
        if (!trimmed.isEmpty())
            addCategory(trimmed);
        for (const auto& fileName : fileNames) {
            const QString key = normalizeKey(fileName);
            if (key.isEmpty())
                continue;
            if (trimmed.isEmpty())
                m_assignments.remove(key);
            else
                m_assignments.insert(key, trimmed);
        }
    }

    bool renameCategory(const QString& oldName, const QString& newName)
    {
        const QString from = oldName.trimmed();
        const QString to = newName.trimmed();
        if (from.isEmpty() || to.isEmpty() || from == to)
            return false;
        bool changed = false;
        const int idx = m_categories.indexOf(from);
        if (idx >= 0) {
            if (m_categories.contains(to))
                m_categories.removeAt(idx);
            else
                m_categories[idx] = to;
            changed = true;
        }
        for (auto it = m_assignments.begin(); it != m_assignments.end(); ++it) {
            if (it.value() == from) {
                it.value() = to;
                changed = true;
            }
        }
        if (changed && !m_categories.contains(to))
            m_categories.append(to);
        return changed;
    }

    bool removeCategory(const QString& category)
    {
        const QString target = category.trimmed();
        if (target.isEmpty())
            return false;
        bool changed = m_categories.removeAll(target) > 0;
        for (auto it = m_assignments.begin(); it != m_assignments.end();) {
            if (it.value() == target) {
                it = m_assignments.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        return changed;
    }

    QJsonObject toJson() const
    {
        QJsonArray cats;
        for (const auto& cat : m_categories)
            cats.append(cat);
        QJsonObject assigns;
        QStringList keys = m_assignments.keys();
        keys.sort(Qt::CaseInsensitive);
        for (const auto& key : keys)
            assigns.insert(key, m_assignments.value(key));
        return QJsonObject{
            { QStringLiteral("version"), 1 },
            { QStringLiteral("categories"), cats },
            { QStringLiteral("assignments"), assigns },
        };
    }

   private:
    QStringList m_categories;
    QHash<QString, QString> m_assignments;
};
