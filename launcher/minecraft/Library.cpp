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

#include "Library.h"
#include "MinecraftInstance.h"
#include "MirrorDownload.h"
#include "LibraryDownloadPatches.h"
#include "update/ExternalPrismCache.h"
#include "net/Request.h"

#include <QCryptographicHash>
#include <QSaveFile>

#include "Application.h"
#include <BuildConfig.h>
#include <FileSystem.h>
#include <net/ApiRequest.h>
#include <net/ChecksumValidator.h>

static bool matchesSha1(const QString& path, const QString& expected)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha1);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file)
        && hash.result().toHex().compare(expected.toLatin1(), Qt::CaseInsensitive) == 0;
}

QString Library::bundledFile(const QString& storage, const QString& overridePath) const
{
    if (overridePath.isEmpty() || (isAlwaysStale() && !isLocal()))
        return {};
    const auto relative = QDir::cleanPath(QDir::fromNativeSeparators(storage));
    if (QDir::isAbsolutePath(relative) || relative == ".." || relative.startsWith("../"))
        return {};
    const auto path = QDir(overridePath).absoluteFilePath(relative);
    if (!QFileInfo(path).isFile() || QFileInfo(path).size() == 0)
        return {};

    // Use the same checksum for selecting the launch file and skipping its
    // download. A damaged bundled file must never shadow a repaired cache file.
    QString sha1;
    if (m_mojangDownloads) {
        if (!isNative() && m_mojangDownloads->artifact)
            sha1 = m_mojangDownloads->artifact->sha1;
        if (isNative()) {
            for (auto it = m_mojangDownloads->classifiers.cbegin(); it != m_mojangDownloads->classifiers.cend(); ++it) {
                auto spec = m_name;
                spec.setClassifier(it.key());
                if (spec.toPath(m_filename) == storage && it.value()) {
                    sha1 = it.value()->sha1;
                    break;
                }
            }
        }
    }
    if (!sha1.isEmpty() && !matchesSha1(path, sha1))
        return {};
    return path;
}

// ForgeWrapper opens Maven coordinates relative to one library directory.
QString Library::ensureInstanceArtifact(const RuntimeContext& context, const QString& root) const
{
    const auto relative = QDir::cleanPath(QDir::fromNativeSeparators(storageSuffix(context)));
    if (relative.isEmpty() || relative == "." || relative == ".." || relative.startsWith("../") || QDir::isAbsolutePath(relative))
        return QObject::tr("Invalid library path: %1").arg(relative);
    if (!bundledFile(relative, root).isEmpty())
        return {};

    const auto destination = QDir(root).absoluteFilePath(relative);
    // A local-only artifact may also use the legacy flat instance layout.
    const auto source = isLocal() ? QDir(root).filePath(QFileInfo(relative).fileName())
                                  : QDir(storagePrefix()).filePath(relative);
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly) || input.size() == 0)
        return QObject::tr("Missing required library %1 (checked %2).").arg(destination, source);

    // Do not follow a package-supplied link outside the instance on repair.
    QDir parent(root);
    const auto parts = relative.split('/');
    for (const auto& part : parts.mid(0, parts.size() - 1)) {
        QFileInfo child(parent.filePath(part));
        if (child.isSymLink() || child.isJunction() || !parent.mkpath(part) || !parent.cd(part))
            return QObject::tr("Could not prepare library directory %1.").arg(child.absoluteFilePath());
    }
    if (QFileInfo(destination).isSymLink())
        return QObject::tr("Could not replace linked library %1.").arg(destination);
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly))
        return QObject::tr("Could not write library %1: %2").arg(destination, output.errorString());
    const auto expected = m_mojangDownloads && m_mojangDownloads->artifact ? m_mojangDownloads->artifact->sha1 : QString();
    QCryptographicHash hash(QCryptographicHash::Sha1);
    char buffer[65536];
    qint64 count;
    while ((count = input.read(buffer, sizeof(buffer))) > 0) {
        if (output.write(buffer, count) != count)
            return QObject::tr("Could not write library %1: %2").arg(destination, output.errorString());
        if (!expected.isEmpty())
            hash.addData(QByteArrayView(buffer, count));
    }
    if (count < 0 || (!expected.isEmpty() && hash.result().toHex().compare(expected.toLatin1(), Qt::CaseInsensitive) != 0))
        return QObject::tr("Could not verify required library %1 from %2.").arg(destination, source);
    if (!output.commit())
        return QObject::tr("Could not save library %1: %2").arg(destination, output.errorString());
    return {};
}

/**
 * @brief Collect applicable files for the library.
 *
 * Depending on whether the library is native or not, it adds paths to the
 * appropriate lists for jar files, native libraries for 32-bit, and native
 * libraries for 64-bit.
 *
 * @param runtimeContext The current runtime context.
 * @param jar List to store paths for jar files.
 * @param native List to store paths for native libraries.
 * @param native32 List to store paths for 32-bit native libraries.
 * @param native64 List to store paths for 64-bit native libraries.
 * @param overridePath Optional path to override the default storage path.
 */
void Library::getApplicableFiles(const RuntimeContext& runtimeContext,
                                 QStringList& jar,
                                 QStringList& native,
                                 QStringList& native32,
                                 QStringList& native64,
                                 const QString& overridePath) const
{
    bool local = isLocal();
    // Lambda function to get the absolute file path
    auto actualPath = [this, local, overridePath](QString relPath) {
        const auto bundled = bundledFile(relPath, overridePath);
        if (!bundled.isEmpty())
            return bundled;
        relPath = FS::RemoveInvalidPathChars(relPath);
        QFileInfo out(FS::PathCombine(storagePrefix(), relPath));
        if (local && !overridePath.isEmpty()) {
            QString fileName = out.fileName();
            return QFileInfo(FS::PathCombine(overridePath, fileName)).absoluteFilePath();
        }
        return out.absoluteFilePath();
    };

    QString raw_storage = storageSuffix(runtimeContext);
    if (isNative()) {
        if (raw_storage.contains("${arch}")) {
            auto nat32Storage = raw_storage;
            nat32Storage.replace("${arch}", "32");
            auto nat64Storage = raw_storage;
            nat64Storage.replace("${arch}", "64");
            native32 += actualPath(nat32Storage);
            native64 += actualPath(nat64Storage);
        } else {
            native += actualPath(raw_storage);
        }
    } else {
        jar += actualPath(raw_storage);
    }
}

/**
 * @brief Get download requests for the library files.
 *
 * Depending on whether the library is native or not, and the current runtime context,
 * this function prepares download requests for the necessary files. It handles both local
 * and remote files, checks for stale cache entries, and adds checksummed downloads.
 *
 * @param runtimeContext The current runtime context.
 * @param cache Pointer to the HTTP meta cache.
 * @param failedLocalFiles List to store paths for failed local files.
 * @param overridePath Optional path to override the default storage path.
 * @param external Optional read-only source for missing checksummed artifacts.
 * @return QList<Net::Request::Ptr> List of download requests.
 */
QList<Net::Request::Ptr> Library::getDownloads(const RuntimeContext& runtimeContext,
                                                  class HttpMetaCache* cache,
                                                  QStringList& failedLocalFiles,
                                                  const QString& overridePath,
                                                  std::shared_ptr<SettingsObject> settings,
                                                  const ExternalPrismCache* external) const
{
    QList<Net::Request::Ptr> out;
    bool stale = isAlwaysStale();
    bool local = isLocal();

    // Lambda function to check if a local file exists
    auto check_local_file = [this, overridePath, &failedLocalFiles](QString storage) {
        if (!bundledFile(storage, overridePath).isEmpty())
            return true;
        QFileInfo fileinfo(storage);
        QString fileName = fileinfo.fileName();
        auto fullPath = FS::PathCombine(overridePath, fileName);
        QFileInfo localFileInfo(fullPath);
        if (!localFileInfo.isFile()) {
            failedLocalFiles.append(localFileInfo.filePath());
            return false;
        }
        // Imported clients carry the checksum of the preserved bytes, rather
        // than the official client. A broken local artifact is an error; it
        // must not silently become an official download.
        if (m_name.groupId() == "org.lunalauncher.imported" && m_name.artifactId() == "client"
            && m_mojangDownloads && m_mojangDownloads->artifact && !m_mojangDownloads->artifact->sha1.isEmpty()) {
            QFile file(fullPath);
            QCryptographicHash hash(QCryptographicHash::Sha1);
            if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)
                || hash.result().toHex().compare(m_mojangDownloads->artifact->sha1.toLatin1(), Qt::CaseInsensitive) != 0) {
                failedLocalFiles.append(fullPath + QStringLiteral(" (checksum mismatch)"));
                return false;
            }
        }
        return true;
    };

    // Resolve the mirror once per library batch and rewrite all download URLs
    // through the shared implementation so Custom mirrors get the same coverage
    // as the built-in BMCLAPI preset.
    MirrorDownload::ResolvedMirror mirror;
    LibraryDownloadPatches patches;
    {
        auto app = APPLICATION_DYN;
        auto s = settings ? settings.get() : (app ? app->settings() : nullptr);
        if (s)
            mirror = MirrorDownload::resolve(s);
        if (s && s->get("LibraryDownloadPatchesEnabled").toBool())
            patches = LibraryDownloadPatches::current();
    }
    // Lambda function to add a download request
    auto add_download = [this, local, check_local_file, cache, stale, &out, mirror, patches, overridePath, external](QString storage, QString url, QString sha1, QString classifier = {}, qint64 size = -1) {
        if (local) {
            return check_local_file(storage);
        }
        if (!bundledFile(storage, overridePath).isEmpty())
            return true;
        // Rewrite URL for mirror support, keeping the official URL for 429 fallback.
        const QString officialUrl = url;
        auto urls = MirrorDownload::downloadUrls(url, mirror);
        if (!isNative()) classifier = m_name.classifier();
        QStringList matched;
        urls = patches.apply(rawName().serialize(), classifier, officialUrl, urls, &matched);
        if (urls.isEmpty()) urls.append(officialUrl);
        if (!matched.isEmpty()) qInfo() << "Library download patch" << matched << rawName().serialize() << "->" << urls;
        url = urls.constFirst();
        QList<QUrl> fallbacks;
        for (const auto& candidate : urls) fallbacks.append(QUrl(candidate));

        auto entry = cache->resolveEntry("libraries", storage);
        // A cache timestamp/ETag cannot certify the artifact against this profile.
        // After a mismatch, request the bytes even if the server's ETag is unchanged.
        const QFileInfo cached(entry->getFullPath());
        if (!stale && external && !cached.exists()
            && external->seed("libraries/" + storage, sha1, size > 0 ? size : -1, cache, entry))
            return true;
        const bool invalidCache = cached.exists() && ((size > 0 && cached.size() != size)
                                                     || (!sha1.isEmpty() && !matchesSha1(cached.filePath(), sha1)));
#ifdef Q_OS_ANDROID
        // Copied libraries may have no HTTP cache record. A verified immutable
        // artifact is usable even when its original server is unreachable.
        if (!stale && cached.isFile() && !sha1.isEmpty() && !invalidCache)
            return true;
#endif
        if (invalidCache) {
            entry->setETag({});
            entry->setRemoteChangedTimestamp({});
        }
        if (stale || invalidCache)
            entry->setStale(true);
        if (!entry->isStale())
            return true;
        Net::Request::Options options;
        if (stale && !invalidCache) {
            options |= Net::Request::Option::AcceptLocalFiles;
        }

        // Don't add a time limit for the libraries cache entry validity
        options |= Net::Request::Option::MakeEternal;

        auto dl = Net::ApiRequest::makeCached(url, entry, options);
        // Some third-party profiles use zero as a placeholder for an unknown size.
        dl->setExpectedIntegrity(QStringLiteral("sha1"), sha1, size > 0 ? size : -1);
        dl->setFallbackUrls(fallbacks);
        out.append(dl);
        qDebug() << "Download for:" << rawName().serialize() << "storage:" << storage << "url:" << url;
        return true;
    };

    QString raw_storage = storageSuffix(runtimeContext);
    if (m_mojangDownloads) {
        if (isNative()) {
            auto nativeClassifier = getCompatibleNative(runtimeContext);
            if (!nativeClassifier.isNull()) {
                if (nativeClassifier.contains("${arch}")) {
                    auto nat32Classifier = nativeClassifier;
                    nat32Classifier.replace("${arch}", "32");
                    auto nat64Classifier = nativeClassifier;
                    nat64Classifier.replace("${arch}", "64");
                    auto nat32info = m_mojangDownloads->getDownloadInfo(nat32Classifier);
                    if (nat32info) {
                        auto cooked_storage = raw_storage;
                        cooked_storage.replace("${arch}", "32");
                        add_download(cooked_storage, nat32info->url, nat32info->sha1, nat32Classifier, nat32info->size);
                    }
                    auto nat64info = m_mojangDownloads->getDownloadInfo(nat64Classifier);
                    if (nat64info) {
                        auto cooked_storage = raw_storage;
                        cooked_storage.replace("${arch}", "64");
                        add_download(cooked_storage, nat64info->url, nat64info->sha1, nat64Classifier, nat64info->size);
                    }
                } else {
                    auto info = m_mojangDownloads->getDownloadInfo(nativeClassifier);
                    if (info) {
                        add_download(raw_storage, info->url, info->sha1, nativeClassifier, info->size);
                    }
                }
            } else {
                qDebug() << "Ignoring native library" << m_name.serialize() << "because it has no classifier for current OS";
            }
        } else {
            if (m_mojangDownloads->artifact) {
                auto artifact = m_mojangDownloads->artifact;
                add_download(raw_storage, artifact->url, artifact->sha1, {}, artifact->size);
            } else {
                qDebug() << "Ignoring java library" << m_name.serialize() << "because it has no artifact";
            }
        }
    } else {
        auto raw_dl = [this, raw_storage, settings]() {
            if (!m_absoluteURL.isEmpty()) {
                return m_absoluteURL;
            }

            if (m_repositoryURL.isEmpty()) {
                // Check for LibrariesURL override setting
                auto app = APPLICATION_DYN;
                auto s = settings ? settings.get() : (app ? app->settings() : nullptr);
                auto librariesUrl = s ? s->get("LibrariesURL").toString() : QString();
                if (!librariesUrl.isEmpty()) {
                    return librariesUrl + raw_storage;
                }
                return BuildConfig.LIBRARY_BASE + raw_storage;
            }

            if (m_repositoryURL.endsWith('/')) {
                return m_repositoryURL + raw_storage;
            } else {
                return m_repositoryURL + QChar('/') + raw_storage;
            }
        }();
        if (raw_storage.contains("${arch}")) {
            QString cooked_storage = raw_storage;
            QString cooked_dl = raw_dl;
            add_download(cooked_storage.replace("${arch}", "32"), cooked_dl.replace("${arch}", "32"), QString(), QString(getCompatibleNative(runtimeContext)).replace("${arch}", "32"));
            cooked_storage = raw_storage;
            cooked_dl = raw_dl;
            add_download(cooked_storage.replace("${arch}", "64"), cooked_dl.replace("${arch}", "64"), QString(), QString(getCompatibleNative(runtimeContext)).replace("${arch}", "64"));
        } else {
            add_download(raw_storage, raw_dl, QString(), getCompatibleNative(runtimeContext));
        }
    }
    return out;
}

/**
 * @brief Check if the library is active in the given runtime context.
 *
 * This function evaluates rules to determine if the library should be active,
 * considering both general rules and native compatibility.
 *
 * @param runtimeContext The current runtime context.
 * @return bool True if the library is active, false otherwise.
 */
bool Library::isActive(const RuntimeContext& runtimeContext) const
{
    bool result = true;
    if (m_rules.empty()) {
        result = true;
    } else {
        Rule::Action ruleResult = Rule::Disallow;
        for (auto rule : m_rules) {
            Rule::Action temp = rule.apply(runtimeContext);
            if (temp != Rule::Defer)
                ruleResult = temp;
        }
        result = result && (ruleResult == Rule::Allow);
    }
    if (isNative()) {
        result = result && !getCompatibleNative(runtimeContext).isNull();
    }
    return result;
}

/**
 * @brief Check if the library is considered local.
 *
 * @return bool True if the library is local, false otherwise.
 */
bool Library::isLocal() const
{
    return m_hint == "local";
}

/**
 * @brief Check if the library is always considered stale.
 *
 * @return bool True if the library is always stale, false otherwise.
 */
bool Library::isAlwaysStale() const
{
    return m_hint == "always-stale";
}

/**
 * @brief Get the compatible native classifier for the current runtime context.
 *
 * This function attempts to match the current runtime context with the appropriate
 * native classifier.
 *
 * @param runtimeContext The current runtime context.
 * @return QString The compatible native classifier, or an empty string if none is found.
 */
QString Library::getCompatibleNative(const RuntimeContext& runtimeContext) const
{
    // try to match precise classifier "[os]-[arch]"
    auto entry = m_nativeClassifiers.constFind(runtimeContext.getClassifier());
    // try to match imprecise classifier on legacy architectures "[os]"
    if (entry == m_nativeClassifiers.constEnd() && runtimeContext.isLegacyArch())
        entry = m_nativeClassifiers.constFind(runtimeContext.system);

    if (entry == m_nativeClassifiers.constEnd())
        return QString();

    return entry.value();
}

/**
 * @brief Set the storage prefix for the library.
 *
 * @param prefix The storage prefix to set.
 */
void Library::setStoragePrefix(QString prefix)
{
    m_storagePrefix = prefix;
}

/**
 * @brief Get the default storage prefix for libraries.
 *
 * @return QString The default storage prefix.
 */
QString Library::defaultStoragePrefix()
{
    return "libraries/";
}

/**
 * @brief Get the current storage prefix for the library.
 *
 * @return QString The current storage prefix.
 */
QString Library::storagePrefix() const
{
    if (m_storagePrefix.isEmpty()) {
        return defaultStoragePrefix();
    }
    return m_storagePrefix;
}

/**
 * @brief Get the filename for the library in the current runtime context.
 *
 * This function determines the appropriate filename for the library, taking into
 * account native classifiers if applicable.
 *
 * @param runtimeContext The current runtime context.
 * @return QString The filename of the library.
 */
QString Library::filename(const RuntimeContext& runtimeContext) const
{
    if (!m_filename.isEmpty()) {
        return m_filename;
    }
    // non-native? use only the gradle specifier
    if (!isNative()) {
        return m_name.getFileName();
    }

    // otherwise native, override classifiers. Mojang HACK!
    GradleSpecifier nativeSpec = m_name;
    QString nativeClassifier = getCompatibleNative(runtimeContext);
    if (!nativeClassifier.isNull()) {
        nativeSpec.setClassifier(nativeClassifier);
    } else {
        nativeSpec.setClassifier("INVALID");
    }
    return nativeSpec.getFileName();
}

/**
 * @brief Get the display name for the library in the current runtime context.
 *
 * This function returns the display name for the library, defaulting to the filename
 * if no display name is set.
 *
 * @param runtimeContext The current runtime context.
 * @return QString The display name of the library.
 */
QString Library::displayName(const RuntimeContext& runtimeContext) const
{
    if (!m_displayname.isEmpty())
        return m_displayname;
    return filename(runtimeContext);
}

/**
 * @brief Get the storage suffix for the library in the current runtime context.
 *
 * This function determines the appropriate storage suffix for the library, taking into
 * account native classifiers if applicable.
 *
 * @param runtimeContext The current runtime context.
 * @return QString The storage suffix of the library.
 */
QString Library::storageSuffix(const RuntimeContext& runtimeContext) const
{
    // non-native? use only the gradle specifier
    if (!isNative()) {
        return m_name.toPath(m_filename);
    }

    // otherwise native, override classifiers. Mojang HACK!
    GradleSpecifier nativeSpec = m_name;
    QString nativeClassifier = getCompatibleNative(runtimeContext);
    if (!nativeClassifier.isNull()) {
        nativeSpec.setClassifier(nativeClassifier);
    } else {
        nativeSpec.setClassifier("INVALID");
    }
    return nativeSpec.toPath(m_filename);
}
