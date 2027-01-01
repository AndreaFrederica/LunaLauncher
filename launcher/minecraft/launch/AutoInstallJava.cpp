// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2023-2024 Trial97 <alexandru.tripon97@gmail.com>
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

#include "AutoInstallJava.h"
#include <QDir>
#include <QFileInfo>
#include <memory>

#include "Application.h"
#include "FileSystem.h"
#include "MessageLevel.h"
#include "QObjectPtr.h"
#include "SysInfo.h"
#include "java/JavaInstall.h"
#include "java/JavaInstallList.h"
#include "java/JavaUtils.h"
#include "java/JavaVersion.h"
#include "java/download/ArchiveDownloadTask.h"
#include "java/download/ManifestDownloadTask.h"
#include "java/download/SymlinkTask.h"
#include "meta/Index.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "net/Mode.h"
#include "tasks/SequentialTask.h"

AutoInstallJava::AutoInstallJava(LaunchTask* parent)
    : LaunchStep(parent), m_instance(dynamic_cast<MinecraftInstance*>(m_parent->instance())), m_supported_arch(SysInfo::getSupportedJavaArchitecture()) {};

void AutoInstallJava::executeTask()
{
    auto settings = m_instance->settings();
    if (!APPLICATION->settings()->get("AutomaticJavaSwitch").toBool()) {
        emit logLine(tr("Automatic Java selection is disabled in launcher settings."), MessageLevel::Launcher);
        emitSucceeded();
        return;
    }
    if (settings->get("OverrideJavaLocation").toBool() && !settings->get("AutomaticJava").toBool() &&
        QFileInfo::exists(settings->get("JavaPath").toString())) {
        emit logLine(tr("Using the Java installation selected manually for this instance."), MessageLevel::Launcher);
        emitSucceeded();
        return;
    }
    const auto profile = m_instance->getPackProfile()->getProfile();
    const auto compatibleMajors = profile->getCompatibleJavaMajors();
    if (compatibleMajors.isEmpty()) {
        emitSucceeded();
        return;
    }
    const auto pins = JavaUtils::pinnedJavaPaths().value_or(QJsonObject{});
    for (int major : compatibleMajors) {
        const auto pinned = pins.value(QString::number(major)).toString().trimmed();
        if (pinned.isEmpty())
            continue;
        const auto resolved = FS::ResolveExecutable(pinned);
        if (resolved.isEmpty()) {
            emit logLine(tr("Could not find the pinned Java %1 executable: %2").arg(major).arg(pinned), MessageLevel::Warning);
            continue;
        }
        setJavaPath(resolved);
        return;
    }
    auto javas = APPLICATION->javalist();
    m_current_task = javas->getLoadTask();
    const auto selectLocal = [this, javas, compatibleMajors, preferred = profile->recommendedJavaMajor()] {
        if (!isRunning()) return;
        std::shared_ptr<JavaInstall> selected;
        for (int i = 0; i < javas->count(); ++i) {
            const auto java = std::dynamic_pointer_cast<JavaInstall>(javas->at(i));
            if (!java || !compatibleMajors.contains(java->id.major())) continue;
            if (!selected || java->id.major() == preferred)
                selected = java;
            if (!preferred || java->id.major() == preferred)
                break;
        }
        if (selected) {
            if (!selected->is_64bit)
                emit logLine(tr("The automatic Java mechanism detected a 32-bit installation of Java."), MessageLevel::Launcher);
            setJavaPath(selected->path);
            return;
        }
        tryManagedJava();
    };
    if (!m_current_task) {
        selectLocal();
        return;
    }
    connect(m_current_task.get(), &Task::finished, this, selectLocal);
    connect(m_current_task.get(), &Task::progress, this, &AutoInstallJava::setProgress);
    connect(m_current_task.get(), &Task::stepProgress, this, &AutoInstallJava::propagateStepProgress);
    connect(m_current_task.get(), &Task::status, this, &AutoInstallJava::setStatus);
    connect(m_current_task.get(), &Task::details, this, &AutoInstallJava::setDetails);
    emit progressReportingRequest();
}

void AutoInstallJava::tryManagedJava()
{
    if (!APPLICATION->settings()->get("AutomaticJavaDownload").toBool()) {
        emit logLine(tr("No compatible Java version was found. Using the configured Java path."), MessageLevel::Warning);
        emitSucceeded();
        return;
    }
    if (m_supported_arch.isEmpty()) {
        emit logLine(tr("Your system (%1-%2) is not compatible with automatic Java installation. Using the default Java path.")
                         .arg(SysInfo::currentSystem(), SysInfo::useQTForArch()),
                     MessageLevel::Warning);
        emitSucceeded();
        return;
    }
    const auto profile = m_instance->getPackProfile()->getProfile();
    for (const int major : profile->getCompatibleJavaMajors()) {
        m_runtimeName = profile->runtimeForJavaMajor(major);
        if (!m_runtimeName.isEmpty())
            break;
    }
    if (m_runtimeName.isEmpty()) {
        emit logLine(tr("Your meta information is out of date or doesn't have the information necessary to determine what installation of "
                        "Java should be used. "
                        "Using the default Java path."),
                     MessageLevel::Warning);
        emitSucceeded();
        return;
    }
    QDir javaDir(APPLICATION->javaPath());
    auto relativeBinary = FS::PathCombine(m_runtimeName, "bin", JavaUtils::javaExecutable);
    auto wantedJavaPath = javaDir.absoluteFilePath(relativeBinary);
    if (QFileInfo::exists(wantedJavaPath)) {
        setJavaPathFromPartial();
        return;
    }
    auto versionList = APPLICATION->metadataIndex()->get("net.minecraft.java");
    m_current_task = versionList->getLoadTask();
    connect(m_current_task.get(), &Task::succeeded, this, &AutoInstallJava::tryNextMajorJava);
    connect(m_current_task.get(), &Task::failed, this, [this](const QString& reason) {
        // Older Meta mirrors can provide game components without a Java catalog.
        emit logLine(tr("Could not load the Java catalog. Using the configured Java path. %1").arg(reason), MessageLevel::Warning);
        emitSucceeded(); // CheckJava and VerifyJavaInstall still validate the configured executable.
    });
    connect(m_current_task.get(), &Task::progress, this, &AutoInstallJava::setProgress);
    connect(m_current_task.get(), &Task::stepProgress, this, &AutoInstallJava::propagateStepProgress);
    connect(m_current_task.get(), &Task::status, this, &AutoInstallJava::setStatus);
    connect(m_current_task.get(), &Task::details, this, &AutoInstallJava::setDetails);
    if (!m_current_task->isRunning()) {
        m_current_task->start();
    }
    emit progressReportingRequest();
}

void AutoInstallJava::setJavaPath(QString path)
{
    auto settings = m_instance->settings();
    settings->set("OverrideJavaLocation", true);
    settings->set("JavaPath", path);
    settings->set("AutomaticJava", true);
    emit logLine(tr("Compatible Java found at: %1.").arg(path), MessageLevel::Launcher);
    emitSucceeded();
}

void AutoInstallJava::setJavaPathFromPartial()
{
    QDir javaDir(APPLICATION->javaPath());
    // just checking if the executable is there should suffice
    // but if needed this can be achieved through refreshing the javalist
    // and retrieving the path that contains the java name
    auto relativeBinary = FS::PathCombine(m_runtimeName, "bin", JavaUtils::javaExecutable);
    auto finalPath = javaDir.absoluteFilePath(relativeBinary);
    if (QFileInfo::exists(finalPath)) {
        setJavaPath(finalPath);
    } else {
        emit logLine(tr("No compatible Java version was found (the binary file does not exist). Using the default one."),
                     MessageLevel::Warning);
        emitSucceeded();
    }
    return;
}

void AutoInstallJava::downloadJava(Meta::Version::Ptr version, QString javaName)
{
    auto runtimes = version->data()->runtimes;
    for (auto java : runtimes) {
        if (java->runtimeOS == m_supported_arch && java->name() == javaName) {
            QDir javaDir(APPLICATION->javaPath());
            auto final_path = javaDir.absoluteFilePath(java->m_name);
            auto deletePath = [final_path] { FS::deletePath(final_path); };
            switch (java->downloadType) {
                case Java::DownloadType::Manifest:
                    m_current_task = makeShared<Java::ManifestDownloadTask>(java->url, final_path, java->checksumType, java->checksumHash);
                    break;
                case Java::DownloadType::Archive:
                    m_current_task = makeShared<Java::ArchiveDownloadTask>(java->url, final_path, java->checksumType, java->checksumHash);
                    break;
                case Java::DownloadType::Unknown:
                    deletePath();
                    emitFailed(tr("Could not determine Java download type!"));
                    return;
            }
#if defined(Q_OS_MACOS)
            auto seq = makeShared<SequentialTask>(tr("Install Java"));
            seq->addTask(m_current_task);
            seq->addTask(makeShared<Java::SymlinkTask>(final_path));
            m_current_task = seq;
#endif
            connect(m_current_task.get(), &Task::failed, this, [this, deletePath](const QString& reason) {
                deletePath();
                emit logLine(reason, MessageLevel::Warning);
                tryNextMajorJava();
            });
            connect(m_current_task.get(), &Task::aborted, this, deletePath);
            connect(m_current_task.get(), &Task::succeeded, this, &AutoInstallJava::setJavaPathFromPartial);
            connect(m_current_task.get(), &Task::progress, this, &AutoInstallJava::setProgress);
            connect(m_current_task.get(), &Task::stepProgress, this, &AutoInstallJava::propagateStepProgress);
            connect(m_current_task.get(), &Task::status, this, &AutoInstallJava::setStatus);
            connect(m_current_task.get(), &Task::details, this, &AutoInstallJava::setDetails);
            m_current_task->start();
            return;
        }
    }
    tryNextMajorJava();
}

void AutoInstallJava::tryNextMajorJava()
{
    if (!isRunning())
        return;
    auto versionList = APPLICATION->metadataIndex()->get("net.minecraft.java");
    auto packProfile = m_instance->getPackProfile();
    const auto profile = packProfile->getProfile();
    const auto majorJavaVersions = profile->getCompatibleJavaMajors();
    while (m_majorJavaVersionIndex < majorJavaVersions.size()) {
        const auto major = majorJavaVersions[m_majorJavaVersionIndex];
        // getVersion creates a placeholder even when this mirror doesn't publish that major.
        if (versionList->hasVersion(QString("java%1").arg(major)) && !profile->runtimeForJavaMajor(major).isEmpty())
            break;
        ++m_majorJavaVersionIndex;
    }
    if (m_majorJavaVersionIndex >= majorJavaVersions.length()) {
        emit logLine(
            tr("No versions of Java were found for your operating system: %1-%2").arg(SysInfo::currentSystem(), SysInfo::useQTForArch()),
            MessageLevel::Warning);
        emit logLine(tr("No compatible version of Java was found. Using the default one."), MessageLevel::Warning);
        emitSucceeded();
        return;
    }
    auto majorJavaVersion = majorJavaVersions[m_majorJavaVersionIndex];
    m_majorJavaVersionIndex++;
    m_runtimeName = profile->runtimeForJavaMajor(majorJavaVersion);
    const auto wantedJavaName = m_runtimeName;

    auto javaMajor = versionList->getVersion(QString("java%1").arg(majorJavaVersion));

    if (javaMajor->isLoaded()) {
        downloadJava(javaMajor, wantedJavaName);
    } else {
        m_current_task = APPLICATION->metadataIndex()->loadVersion("net.minecraft.java", javaMajor->version(), Net::Mode::Online);
        connect(m_current_task.get(), &Task::succeeded, this,
                [this, javaMajor, wantedJavaName] { downloadJava(javaMajor, wantedJavaName); });
        connect(m_current_task.get(), &Task::failed, this, &AutoInstallJava::tryNextMajorJava);
        connect(m_current_task.get(), &Task::progress, this, &AutoInstallJava::setProgress);
        connect(m_current_task.get(), &Task::stepProgress, this, &AutoInstallJava::propagateStepProgress);
        connect(m_current_task.get(), &Task::status, this, &AutoInstallJava::setStatus);
        connect(m_current_task.get(), &Task::details, this, &AutoInstallJava::setDetails);
        if (!m_current_task->isRunning()) {
            m_current_task->start();
        }
    }
}
bool AutoInstallJava::abort()
{
    if (m_current_task && m_current_task->canAbort()) {
        auto status = m_current_task->abort();
        emitAborted();
        return status;
    }
    return Task::abort();
}
