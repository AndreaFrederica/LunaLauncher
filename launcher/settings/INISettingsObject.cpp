/* Copyright 2013-2021 MultiMC Contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "INISettingsObject.h"
#include "Setting.h"

#include <QDebug>
#include <QFile>
#include <QScopedValueRollback>
#include <QFileInfo>
#include <QUuid>

INISettingsObject::INISettingsObject(QStringList paths, QObject* parent) : SettingsObject(parent)
{
    auto first_path = paths.constFirst();
    for (auto path : paths) {
        if (!QFile::exists(path))
            continue;

        if (path != first_path && QFile::exists(path)) {
            // Copy the fallback to the preferred path.
            QFile::copy(path, first_path);
            qDebug() << "Copied settings from" << path << "to" << first_path;
            break;
        }
    }

    m_filePath = first_path;
    m_ini.loadFile(first_path);
}

INISettingsObject::INISettingsObject(QString path, QObject* parent) : SettingsObject(parent)
{
    m_filePath = path;
    m_ini.loadFile(path);
}

void INISettingsObject::setFilePath(const QString& filePath)
{
    m_filePath = filePath;
}

bool INISettingsObject::assignInstanceUuid(const QString& uuid, bool copied)
{
    const QFileInfo file(m_filePath);
    if (m_storeReadOnly || file.isSymLink() || (file.exists() && (!file.isWritable() || m_ini.isEmpty())))
        return false;
    auto updated = m_ini;
    updated.insert("uuid", uuid);
    // A cloned instance must not manage the original's desktop shortcuts.
    if (copied)
        updated.remove("shortcuts");
    if (!updated.saveFile(m_filePath))
        return false;
    m_ini = std::move(updated);
    return true;
}

bool INISettingsObject::resetCopiedIdentity()
{
    return assignInstanceUuid(QUuid::createUuid().toString(QUuid::Id128), true);
}

bool INISettingsObject::refreshInstanceConfig()
{
    INIFile loaded;
    if (m_suspendSave || !loaded.loadFile(m_filePath) || loaded.isEmpty() || loaded == m_ini ||
        loaded.value("uuid") != m_ini.value("uuid") || loaded.value("InstanceType") != m_ini.value("InstanceType"))
        return false;
    QMap<QString, QVariant> before;
    for (const auto& id : settingIds())
        before.insert(id, get(id));
    m_ini = std::move(loaded);
    bool changed = false;
    for (auto it = before.cbegin(); it != before.cend(); ++it) {
        const auto value = get(it.key());
        if (it.value() != value) {
            changed = true;
            emit SettingChanged(*getSetting(it.key()), value);
        }
    }
    return changed;
}

bool INISettingsObject::reload()
{
    INIFile loaded;
    if (!loaded.loadFile(m_filePath))
        return false;
    m_ini = std::move(loaded);
    // Replay Luna's change notifications without scheduling a write for every setting.
    QScopedValueRollback<bool> reloading(m_reloading, true);
    return SettingsObject::reload();
}

void INISettingsObject::suspendSave()
{
    m_suspendSave = true;
}

void INISettingsObject::resumeSave()
{
    m_suspendSave = false;
    if (m_doSave) {
        doSave();
    }
}

void INISettingsObject::resumeSaveWithoutFlush()
{
    m_suspendSave = false;
    m_doSave = false;
}

void INISettingsObject::changeSetting(const Setting& setting, QVariant value)
{
    if (!m_storeReadOnly && contains(setting.id())) {
        // valid value -> set the main config, remove all the sysnonyms
        if (value.isValid()) {
            auto list = setting.configKeys();
            m_ini.set(list.takeFirst(), value);
            for (auto iter : list)
                m_ini.remove(iter);
        }
        // invalid -> remove all (just like resetSetting)
        else {
            for (auto iter : setting.configKeys())
                m_ini.remove(iter);
        }
        doSave();
    }
}

void INISettingsObject::doSave()
{
    if (m_storeReadOnly || m_reloading)
        return;
    if (m_suspendSave) {
        m_doSave = true;
    } else {
        qDebug() << "Saving INI settings to" << m_filePath;
        if (m_ini.saveFile(m_filePath))
            m_doSave = false;
    }
}

void INISettingsObject::resetSetting(const Setting& setting)
{
    // if we have the setting, remove all the synonyms. ALL OF THEM
    if (!m_storeReadOnly && contains(setting.id())) {
        for (auto iter : setting.configKeys())
            m_ini.remove(iter);
        doSave();
    }
}

QVariant INISettingsObject::retrieveValue(const Setting& setting)
{
    // if we have the setting, return value of the first matching synonym
    if (contains(setting.id())) {
        for (auto iter : setting.configKeys()) {
            if (m_ini.contains(iter))
                return m_ini[iter];
        }
    }
    return QVariant();
}
