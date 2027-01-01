// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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

#include "LaunchProfile.h"
#include <Version.h>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QVersionNumber>
#include "VersionFile.h"

void LaunchProfile::clear()
{
    m_minecraftVersion.clear();
    m_minecraftVersionType.clear();
    m_minecraftAssets.reset();
    m_minecraftArguments.clear();
    m_addnJvmArguments.clear();
    m_tweakers.clear();
    m_mainClass.clear();
    m_appletClass.clear();
    m_libraries.clear();
    m_mavenFiles.clear();
    m_agents.clear();
    m_traits.clear();
    m_jarMods.clear();
    m_mainJar.reset();
    m_compatibleJavaMajors.clear();
    m_recommendedJavaMajor = 0;
    m_namedJavaMajor = 0;
    m_compatibleJavaName.clear();
    m_problemSeverity = ProblemSeverity::None;
}

static void applyString(const QString& from, QString& to)
{
    if (from.isEmpty())
        return;
    to = from;
}

void LaunchProfile::applyMinecraftVersion(const QString& id)
{
    applyString(id, this->m_minecraftVersion);
}

void LaunchProfile::applyAppletClass(const QString& appletClass)
{
    applyString(appletClass, this->m_appletClass);
}

void LaunchProfile::applyMainClass(const QString& mainClass)
{
    applyString(mainClass, this->m_mainClass);
}

void LaunchProfile::applyMinecraftArguments(const QString& minecraftArguments)
{
    applyString(minecraftArguments, this->m_minecraftArguments);
}

void LaunchProfile::applyAddnJvmArguments(const QStringList& addnJvmArguments)
{
    this->m_addnJvmArguments.append(addnJvmArguments);
}

void LaunchProfile::applyMinecraftVersionType(const QString& type)
{
    applyString(type, this->m_minecraftVersionType);
}

void LaunchProfile::applyMinecraftAssets(MojangAssetIndexInfo::Ptr assets)
{
    if (assets) {
        m_minecraftAssets = assets;
    }
}

void LaunchProfile::applyTraits(const QSet<QString>& traits)
{
    this->m_traits.unite(traits);
}

void LaunchProfile::applyTweakers(const QStringList& tweakers)
{
    // if the applied tweakers override an existing one, skip it. this effectively moves it later in the sequence
    QStringList newTweakers;
    for (auto& tweaker : m_tweakers) {
        if (tweakers.contains(tweaker)) {
            continue;
        }
        newTweakers.append(tweaker);
    }
    // then just append the new tweakers (or moved original ones)
    newTweakers += tweakers;
    m_tweakers = newTweakers;
}

void LaunchProfile::applyJarMods(const QList<LibraryPtr>& jarMods)
{
    this->m_jarMods.append(jarMods);
}

static int findLibraryByName(QList<LibraryPtr>* haystack, const GradleSpecifier& needle)
{
    int retval = -1;
    for (int i = 0; i < haystack->size(); ++i) {
        if (haystack->at(i)->rawName().matchName(needle)) {
            // only one is allowed.
            if (retval != -1)
                return -1;
            retval = i;
        }
    }
    return retval;
}

void LaunchProfile::applyMods(const QList<LibraryPtr>& mods)
{
    QList<LibraryPtr>* list = &m_mods;
    for (auto& mod : mods) {
        auto modCopy = Library::limitedCopy(mod);

        // find the mod by name.
        const int index = findLibraryByName(list, mod->rawName());
        // mod not found? just add it.
        if (index < 0) {
            list->append(modCopy);
            return;
        }

        auto existingLibrary = list->at(index);
        // if we are higher it means we should update
        if (Version(mod->version()) > Version(existingLibrary->version())) {
            list->replace(index, modCopy);
        }
    }
}

void LaunchProfile::applyCompatibleJavaMajors(QList<int>& javaMajor)
{
    m_compatibleJavaMajors.append(javaMajor);
}

void LaunchProfile::applyCompatibleJavaName(QString javaName)
{
    if (!javaName.isEmpty())
        m_compatibleJavaName = javaName;
}

static const QJsonObject& javaRuntimeDefaults()
{
    static const auto rules = [] {
        Q_INIT_RESOURCE(java_runtime_defaults);
        QFile file(QStringLiteral(":/java/runtime-defaults.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
    }();
    return rules;
}

QPair<int, QString> LaunchProfile::defaultJavaForMinecraft(const QString& version)
{
    static const auto rules = [] {
        QList<QPair<QRegularExpression, QPair<int, QString>>> result;
        for (const auto& entry : javaRuntimeDefaults().value("minecraft").toArray()) {
            const auto rule = entry.toObject();
            const auto pattern = rule.value("versionPattern").toString();
            const auto major = rule.value("major").toInt();
            const auto runtime = rule.value("runtime").toString();
            if (!pattern.isEmpty() && major > 0 && !runtime.isEmpty())
                result.append({ QRegularExpression(pattern), { major, runtime } });
        }
        return result;
    }();
    for (const auto& [pattern, requirement] : rules) {
        if (pattern.match(version).hasMatch())
            return requirement;
    }
    return {};
}

void LaunchProfile::applyLoaderJavaDefaults(const QHash<QString, QString>& enabledComponents, const VersionFile* runtimeProfile)
{
    if (runtimeProfile && !runtimeProfile->compatibleJavaMajors.isEmpty()) {
        m_compatibleJavaMajors = runtimeProfile->compatibleJavaMajors;
        m_compatibleJavaName = runtimeProfile->compatibleJavaName;
        return;
    }

    const auto rules = javaRuntimeDefaults().value("loaders").toArray();
    for (const auto& entry : rules) {
        const auto rule = entry.toObject();
        auto version = enabledComponents.value(rule.value("component").toString());
        if (version.isEmpty()) {
            const auto coordinate = rule.value("library").toString();
            for (const auto& library : m_libraries) {
                if (library->artifactPrefix() == coordinate) {
                    version = library->rawName().version();
                    break;
                }
            }
        }
        if (version.isEmpty())
            continue;
        const auto minimum = QVersionNumber::fromString(rule.value("minimumLoaderVersion").toString());
        const auto maximum = QVersionNumber::fromString(rule.value("maximumLoaderVersionExclusive").toString());
        if (!minimum.isNull() || !maximum.isNull()) {
            const auto installed = QVersionNumber::fromString(version);
            if (installed.isNull() || (!minimum.isNull() && installed < minimum) || (!maximum.isNull() && installed >= maximum))
                continue;
        }
        const auto major = rule.value("major").toInt();
        const auto runtime = rule.value("runtime").toString();
        if (major > 0 && !runtime.isEmpty()) {
            m_compatibleJavaMajors = { major };
            m_compatibleJavaName = runtime;
            return;
        }
    }
    const auto [major, runtime] = defaultJavaForMinecraft(m_minecraftVersion);
    if (major > 0) {
        if (m_compatibleJavaMajors.isEmpty())
            m_compatibleJavaMajors = { major };
        if (m_compatibleJavaName.isEmpty() && m_compatibleJavaMajors.contains(major)) {
            m_compatibleJavaName = runtime;
            m_namedJavaMajor = major;
        }
    }
}

void LaunchProfile::applyPackJava(const QJsonObject& java)
{
    if (java.isEmpty())
        return;
    // Remember which major the source named before pack preferences change the order.
    if (!m_namedJavaMajor && !m_compatibleJavaName.isEmpty())
        m_namedJavaMajor = m_compatibleJavaMajors.value(0);
    if (java.contains("compatible")) {
        QList<int> allowed;
        for (const auto& value : java.value("compatible").toArray()) {
            const int major = value.toInt();
            if (major <= 0) {
                allowed.clear();
                break;
            }
            if (!allowed.contains(major))
                allowed.append(major);
        }
        if (allowed.isEmpty())
            qWarning() << "Ignoring invalid mmc-pack.json java.compatible, expected a non-empty array of positive integers";
        else
            m_compatibleJavaMajors = allowed;
    }
    if (java.contains("recommended")) {
        const int preferred = java.value("recommended").toInt();
        if (preferred > 0 && m_compatibleJavaMajors.contains(preferred)) {
            m_recommendedJavaMajor = preferred;
            m_compatibleJavaMajors.move(m_compatibleJavaMajors.indexOf(preferred), 0);
        } else {
            qWarning() << "Ignoring mmc-pack.json java.recommended outside the compatible Java majors";
        }
    }
}

QString LaunchProfile::runtimeForJavaMajor(int major) const
{
    if (major <= 0 || !m_compatibleJavaMajors.contains(major))
        return {};
    if (!m_compatibleJavaName.isEmpty() && major == (m_namedJavaMajor ? m_namedJavaMajor : m_compatibleJavaMajors.value(0)))
        return m_compatibleJavaName;
    return javaRuntimeDefaults().value("runtimes").toObject().value(QString::number(major)).toString();
}

void LaunchProfile::applyLibrary(LibraryPtr library, const RuntimeContext& runtimeContext)
{
    if (!library->isActive(runtimeContext)) {
        return;
    }

    QList<LibraryPtr>* list = &m_libraries;
    if (library->isNative()) {
        list = &m_nativeLibraries;
    }

    auto libraryCopy = Library::limitedCopy(library);

    // find the library by name.
    const int index = findLibraryByName(list, library->rawName());
    // library not found? just add it.
    if (index < 0) {
        list->append(libraryCopy);
        return;
    }

    auto existingLibrary = list->at(index);
    // if we are higher it means we should update
    if (Version(library->version()) > Version(existingLibrary->version())) {
        list->replace(index, libraryCopy);
    }
}

void LaunchProfile::applyMavenFile(LibraryPtr mavenFile, const RuntimeContext& runtimeContext)
{
    if (!mavenFile->isActive(runtimeContext)) {
        return;
    }

    if (mavenFile->isNative()) {
        return;
    }

    // unlike libraries, we do not keep only one version or try to dedupe them
    m_mavenFiles.append(Library::limitedCopy(mavenFile));
}

void LaunchProfile::applyAgent(const Agent& agent, const RuntimeContext& runtimeContext)
{
    auto lib = agent.library;
    if (!lib->isActive(runtimeContext)) {
        return;
    }

    if (lib->isNative()) {
        return;
    }

    m_agents.append(agent);
}

const LibraryPtr LaunchProfile::getMainJar() const
{
    return m_mainJar;
}

void LaunchProfile::applyMainJar(LibraryPtr jar)
{
    if (jar) {
        m_mainJar = jar;
    }
}

void LaunchProfile::applyProblemSeverity(ProblemSeverity severity)
{
    if (m_problemSeverity < severity) {
        m_problemSeverity = severity;
    }
}

const QList<PatchProblem> LaunchProfile::getProblems() const
{
    // FIXME: implement something that actually makes sense here
    return {};
}

QString LaunchProfile::getMinecraftVersion() const
{
    return m_minecraftVersion;
}

QString LaunchProfile::getAppletClass() const
{
    return m_appletClass;
}

QString LaunchProfile::getMainClass() const
{
    return m_mainClass;
}

const QSet<QString>& LaunchProfile::getTraits() const
{
    return m_traits;
}

const QStringList& LaunchProfile::getTweakers() const
{
    return m_tweakers;
}

bool LaunchProfile::hasTrait(const QString& trait) const
{
    return m_traits.contains(trait);
}

ProblemSeverity LaunchProfile::getProblemSeverity() const
{
    return m_problemSeverity;
}

QString LaunchProfile::getMinecraftVersionType() const
{
    return m_minecraftVersionType;
}

std::shared_ptr<MojangAssetIndexInfo> LaunchProfile::getMinecraftAssets() const
{
    if (!m_minecraftAssets) {
        return std::make_shared<MojangAssetIndexInfo>("legacy");
    }
    return m_minecraftAssets;
}

QString LaunchProfile::getMinecraftArguments() const
{
    return m_minecraftArguments;
}

const QStringList& LaunchProfile::getAddnJvmArguments() const
{
    return m_addnJvmArguments;
}

const QList<LibraryPtr>& LaunchProfile::getJarMods() const
{
    return m_jarMods;
}

const QList<LibraryPtr>& LaunchProfile::getLibraries() const
{
    return m_libraries;
}

const QList<LibraryPtr>& LaunchProfile::getNativeLibraries() const
{
    return m_nativeLibraries;
}

const QList<LibraryPtr>& LaunchProfile::getMavenFiles() const
{
    return m_mavenFiles;
}

const QList<Agent>& LaunchProfile::getAgents() const
{
    return m_agents;
}

const QList<int>& LaunchProfile::getCompatibleJavaMajors() const
{
    return m_compatibleJavaMajors;
}

const QString LaunchProfile::getCompatibleJavaName() const
{
    return m_compatibleJavaMajors.isEmpty() ? m_compatibleJavaName : runtimeForJavaMajor(m_compatibleJavaMajors.first());
}

void LaunchProfile::getLibraryFiles(const RuntimeContext& runtimeContext,
                                    QStringList& jars,
                                    QStringList& nativeJars,
                                    const QString& overridePath,
                                    const QString& tempPath,
                                    bool addJarMods) const
{
    QStringList native32, native64;
    jars.clear();
    nativeJars.clear();
    for (auto lib : getLibraries()) {
        lib->getApplicableFiles(runtimeContext, jars, nativeJars, native32, native64, overridePath);
    }
    // NOTE: order is important here, add main jar last to the lists
    if (m_mainJar) {
        // FIXME: HACK!! jar modding is weird and unsystematic!
        if (m_jarMods.size() && addJarMods) {
            QDir tempDir(tempPath);
            jars.append(tempDir.absoluteFilePath("minecraft.jar"));
        } else {
            m_mainJar->getApplicableFiles(runtimeContext, jars, nativeJars, native32, native64, overridePath);
        }
    }
    for (auto lib : getNativeLibraries()) {
        lib->getApplicableFiles(runtimeContext, jars, nativeJars, native32, native64, overridePath);
    }
    if (runtimeContext.javaArchitecture == "32") {
        nativeJars.append(native32);
    } else if (runtimeContext.javaArchitecture == "64") {
        nativeJars.append(native64);
    }
}
