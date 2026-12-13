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

#include "OneSixVersionFormat.h"
#include <Json.h>
#include <minecraft/MojangVersionFormat.h>
#include <QList>
#include "java/JavaMetadata.h"

#include <QRegularExpression>
#include <memory>

using namespace Json;

static Result<QString> optionalPatchString(const QJsonObject& root, const QString& key)
{
    if (root.contains(key)) {
        return Json::requireIsType<QString>(root, key);
    }
    return {};
}

Result<LibraryPtr> OneSixVersionFormat::libraryFromJson(ProblemContainer& problems, const QJsonObject& libObj, const QString& filename)
{
    TRY_INTO(const auto& out, MojangVersionFormat::libraryFromJson(problems, libObj, filename))
    TRY_INTO(out->m_hint, optionalPatchString(libObj, "MMC-hint"))
    TRY_INTO(out->m_absoluteURL, optionalPatchString(libObj, "MMC-absulute_url"))
    if (libObj.contains("MMC-absoluteUrl")) {
        TRY_INTO(out->m_absoluteURL, Json::requireIsType<QString>(libObj, "MMC-absoluteUrl"))
    }
    TRY_INTO(out->m_filename, optionalPatchString(libObj, "MMC-filename"))
    TRY_INTO(out->m_displayname, optionalPatchString(libObj, "MMC-displayname"))
    return out;
}

QJsonObject OneSixVersionFormat::libraryToJson(Library* library)
{
    QJsonObject libRoot = MojangVersionFormat::libraryToJson(library);
    if (!library->m_absoluteURL.isEmpty()) {
        libRoot.insert("MMC-absoluteUrl", library->m_absoluteURL);
    }
    if (!library->m_hint.isEmpty()) {
        libRoot.insert("MMC-hint", library->m_hint);
    }
    if (!library->m_filename.isEmpty()) {
        libRoot.insert("MMC-filename", library->m_filename);
    }
    if (!library->m_displayname.isEmpty()) {
        libRoot.insert("MMC-displayname", library->m_displayname);
    }
    return libRoot;
}

Result<VersionFilePtr> OneSixVersionFormat::versionFileFromJson(const QJsonDocument& doc, const QString& filename, const bool requireOrder)
{
    auto out = std::make_shared<VersionFile>();
    if (doc.isEmpty() || doc.isNull()) {
        return std::unexpected(filename + " is empty or null");
    }
    if (!doc.isObject()) {
        return std::unexpected(filename + " is not an object");
    }

    QJsonObject root = doc.object();

    TRY(Meta::parseFormatVersion(root, false))

    if (requireOrder) {
        if (root.contains("order")) {
            TRY_INTO(out->order, Json::requireIsType<int>(root, "order"))
        } else {
            // FIXME: evaluate if we don't want to return unexpected
            qCritical() << filename << "doesn't contain an order field";
        }
    }

    out->name = root.value("name").toString();

    if (root.contains("uid")) {
        out->uid = root.value("uid").toString();
    } else {
        out->uid = root.value("fileId").toString();
    }

    static const QRegularExpression s_validUidRegex{ QRegularExpression::anchoredPattern(
        QStringLiteral(R"([a-zA-Z0-9-_]+(?:\.[a-zA-Z0-9-_]+)*)")) };
    if (!s_validUidRegex.match(out->uid).hasMatch()) {
        qCritical() << "The component's 'uid' contains illegal characters! UID:" << out->uid;
        out->addProblem(ProblemSeverity::Error,
                        QObject::tr("The component's 'uid' contains illegal characters! This can cause security issues."));
    }

    out->version = root.value("version").toString();

    TRY(MojangVersionFormat::readVersionProperties(root, out.get()))

    // added for legacy Minecraft window embedding, TODO: remove
    TRY_INTO(out->appletClass, optionalPatchString(root, "appletClass"))

    if (root.contains("+tweakers")) {
        TRY_INTO(const auto& tweakers, Json::requireIsArrayOf<QString>(root, "+tweakers"))
        out->addTweakers.append(tweakers);
    }
    if (root.contains("+traits")) {
        TRY_INTO(const auto& traits, Json::requireIsArrayOf<QString>(root, "+traits"))
        for (const auto& trait : traits)
            out->traits.insert(trait);
    }
    if (root.contains("+jvmArgs")) {
        TRY_INTO(const auto& arguments, Json::requireIsArrayOf<QString>(root, "+jvmArgs"))
        out->addnJvmArguments.append(arguments);
    }

    auto readLibs = [&root, &out, &filename](const QString& key, QList<LibraryPtr>& dest, auto parse) -> Result<> {
        TRY_INTO(const auto& entries, Json::requireIsType<QJsonArray>(root, key))
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto field = QStringLiteral("%1[%2]").arg(key).arg(i);
            TRY_INTO(const auto& obj, Json::requireIsType<QJsonObject>(entries.at(i), field))
            auto library = parse(*out, obj, filename);
            if (!library)
                return std::unexpected(field + ": " + library.error());
            dest.append(*library);
        }
        return {};
    };
    if (root.contains("jarMods")) {
        TRY(readLibs("jarMods", out->jarMods, jarModFromJson))
    } else if (root.contains("+jarMods")) {
        TRY(readLibs("+jarMods", out->jarMods, [&out](auto& problems, const auto& obj, const auto& file) {
            return plusJarModFromJson(problems, obj, file, out->name);
        }))
    }
    if (root.contains("mods")) {
        TRY(readLibs("mods", out->mods, modFromJson))
    }

    bool hasPlusLibs = root.contains("+libraries");
    bool hasLibs = root.contains("libraries");
    if (hasPlusLibs && hasLibs) {
        out->addProblem(ProblemSeverity::Warning,
                        QObject::tr("Version file has both '+libraries' and 'libraries'. This is no longer supported."));
        TRY(readLibs("libraries", out->libraries, libraryFromJson))
        TRY(readLibs("+libraries", out->libraries, libraryFromJson))
    } else if (hasLibs) {
        TRY(readLibs("libraries", out->libraries, libraryFromJson))
    } else if (hasPlusLibs) {
        TRY(readLibs("+libraries", out->libraries, libraryFromJson))
    }

    if (root.contains("mavenFiles")) {
        TRY(readLibs("mavenFiles", out->mavenFiles, libraryFromJson))
    }

    if (root.contains("+agents")) {
        TRY_INTO(const auto& arr, Json::requireIsType<QJsonArray>(root, "+agents"))
        for (auto agentVal : arr) {
            TRY_INTO(const auto& agentObj, Json::requireIsType<QJsonObject>(agentVal))
            TRY_INTO(const auto& lib, libraryFromJson(*out, agentObj, filename))

            TRY_INTO(const auto& arg, optionalPatchString(agentObj, "argument"))

            out->agents.append(Agent{ .library = lib, .argument = arg });
        }
    }

    // if we have mainJar, just use it
    if (root.contains("mainJar")) {
        TRY_INTO(out->mainJar, Json::requireIsType<QJsonObject>(root, "mainJar").and_then([&out, filename](const auto& v) {
            return OneSixVersionFormat::libraryFromJson(*out, v, filename);
        }))
    }
    // else reconstruct it from downloads and id ... if that's available
    else if (!out->minecraftVersion.isEmpty()) {
        auto lib = std::make_shared<Library>();
        lib->setRawName(GradleSpecifier(QString("com.mojang:minecraft:%1:client").arg(out->minecraftVersion)));
        // we have a reliable client download, use it.
        if (out->mojangDownloads.contains("client")) {
            auto libDlInfo = std::make_shared<MojangLibraryDownloadInfo>();
            libDlInfo->artifact = out->mojangDownloads["client"];
            lib->setMojangDownloadInfo(libDlInfo);
        }
        // we got nothing...
        else {
            out->addProblem(
                ProblemSeverity::Error,
                QObject::tr("URL for the main jar could not be determined - Mojang removed the server that we used as fallback."));
        }
        out->mainJar = lib;
    }

    if (root.contains("requires")) {
        TRY(Meta::parseRequires(root, &out->m_requires))
    }
    QString dependsOnMinecraftVersion = root.value("mcVersion").toString();
    if (!dependsOnMinecraftVersion.isEmpty()) {
        Meta::Require mcReq;
        mcReq.uid = "net.minecraft";
        mcReq.equalsVersion = dependsOnMinecraftVersion;
        if (!out->m_requires.contains(mcReq)) {
            out->m_requires.insert(mcReq);
        }
    }
    if (root.contains("conflicts")) {
        TRY(Meta::parseRequires(root, &out->conflicts, "conflicts"))
    }
    if (root.contains("volatile")) {
        TRY_INTO(out->m_volatile, requireBoolean(root, "volatile"))
    }

    if (root.contains("runtimes")) {
        TRY_INTO(const auto& runtimes, Json::requireIsType<QJsonArray>(root, "runtimes"))
        for (qsizetype i = 0; i < runtimes.size(); ++i) {
            const auto field = QStringLiteral("%1: runtimes[%2]").arg(filename).arg(i);
            TRY_INTO(const auto& runtime, Json::requireIsType<QJsonObject>(runtimes.at(i), field))
            auto metadata = Java::parseJavaMeta(runtime);
            if (!metadata)
                return std::unexpected(field + ": " + metadata.error());
            out->runtimes.append(*metadata);
        }
    }

    /* removed features that shouldn't be used */
    if (root.contains("tweakers")) {
        out->addProblem(ProblemSeverity::Error, QObject::tr("Version file contains unsupported element 'tweakers'"));
    }
    if (root.contains("-libraries")) {
        out->addProblem(ProblemSeverity::Error, QObject::tr("Version file contains unsupported element '-libraries'"));
    }
    if (root.contains("-tweakers")) {
        out->addProblem(ProblemSeverity::Error, QObject::tr("Version file contains unsupported element '-tweakers'"));
    }
    if (root.contains("-minecraftArguments")) {
        out->addProblem(ProblemSeverity::Error, QObject::tr("Version file contains unsupported element '-minecraftArguments'"));
    }
    if (root.contains("+minecraftArguments")) {
        out->addProblem(ProblemSeverity::Error, QObject::tr("Version file contains unsupported element '+minecraftArguments'"));
    }
    return out;
}

QJsonDocument OneSixVersionFormat::versionFileToJson(const VersionFilePtr& patch)
{
    QJsonObject root;
    writeString(root, "name", patch->name);

    writeString(root, "uid", patch->uid);

    writeString(root, "version", patch->version);

    Meta::serializeFormatVersion(root, 1);

    MojangVersionFormat::writeVersionProperties(patch.get(), root);

    if (patch->mainJar) {
        root.insert("mainJar", libraryToJson(patch->mainJar.get()));
    }
    writeString(root, "appletClass", patch->appletClass);
    writeStringList(root, "+tweakers", patch->addTweakers);
    writeStringList(root, "+traits", patch->traits.values());
    writeStringList(root, "+jvmArgs", patch->addnJvmArguments);
    if (!patch->agents.isEmpty()) {
        QJsonArray array;
        for (const auto& value : patch->agents) {
            QJsonObject agentOut = OneSixVersionFormat::libraryToJson(value.library.get());
            if (!value.argument.isEmpty()) {
                agentOut.insert("argument", value.argument);
            }

            array.append(agentOut);
        }
        root.insert("+agents", array);
    }
    if (!patch->libraries.isEmpty()) {
        QJsonArray array;
        for (const auto& value : patch->libraries) {
            array.append(OneSixVersionFormat::libraryToJson(value.get()));
        }
        root.insert("libraries", array);
    }
    if (!patch->mavenFiles.isEmpty()) {
        QJsonArray array;
        for (const auto& value : patch->mavenFiles) {
            array.append(OneSixVersionFormat::libraryToJson(value.get()));
        }
        root.insert("mavenFiles", array);
    }
    if (!patch->jarMods.isEmpty()) {
        QJsonArray array;
        for (const auto& value : patch->jarMods) {
            array.append(OneSixVersionFormat::jarModtoJson(value.get()));
        }
        root.insert("jarMods", array);
    }
    if (!patch->mods.isEmpty()) {
        QJsonArray array;
        for (const auto& value : patch->jarMods) {
            array.append(OneSixVersionFormat::modtoJson(value.get()));
        }
        root.insert("mods", array);
    }
    if (!patch->m_requires.empty()) {
        Meta::serializeRequires(root, &patch->m_requires, "requires");
    }
    if (!patch->conflicts.empty()) {
        Meta::serializeRequires(root, &patch->conflicts, "conflicts");
    }
    if (patch->m_volatile) {
        root.insert("volatile", true);
    }
    // write the contents to a json document.
    {
        QJsonDocument out;
        out.setObject(root);
        return out;
    }
}

Result<LibraryPtr> OneSixVersionFormat::plusJarModFromJson([[maybe_unused]] ProblemContainer& problems,
                                                           const QJsonObject& libObj,
                                                           const QString& filename,
                                                           const QString& originalName)
{
    LibraryPtr out = std::make_shared<Library>();
    if (!libObj.contains("name")) {
        return std::unexpected(filename + " contains a jarmod that doesn't have a 'name' field");
    }

    // just make up something unique on the spot for the library name.
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    out->setRawName(GradleSpecifier("org.multimc.jarmods:" + id + ":1"));

    // filename override is the old name
    TRY_INTO(const auto& name, Json::requireIsType<QString>(libObj, "name"))
    out->setFilename(name);

    // it needs to be local, it is stored in the instance jarmods folder
    out->setHint("local");

    // read the original name if present - some versions did not set it
    // it is the original jar mod filename before it got renamed at the point of addition
    auto displayName = libObj.value("originalName").toString();
    if (displayName.isEmpty()) {
        auto fixed = originalName;
        fixed.remove(" (jar mod)");
        out->setDisplayName(fixed);
    } else {
        out->setDisplayName(displayName);
    }
    return out;
}

Result<LibraryPtr> OneSixVersionFormat::jarModFromJson(ProblemContainer& problems, const QJsonObject& libObj, const QString& filename)
{
    return libraryFromJson(problems, libObj, filename);
}

QJsonObject OneSixVersionFormat::jarModtoJson(Library* jarmod)
{
    return libraryToJson(jarmod);
}

Result<LibraryPtr> OneSixVersionFormat::modFromJson(ProblemContainer& problems, const QJsonObject& libObj, const QString& filename)
{
    return libraryFromJson(problems, libObj, filename);
}

QJsonObject OneSixVersionFormat::modtoJson(Library* jarmod)
{
    return libraryToJson(jarmod);
}
