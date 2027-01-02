// SPDX-License-Identifier: GPL-3.0-only

#include "CleanroomMeta.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <functional>
#include <utility>

#include "Application.h"
#include <QFileInfo>
#include "settings/SettingsObject.h"
#include "FileSystem.h"
#include "Json.h"
#include "archive/ArchiveReader.h"
#include "meta/BaseEntity.h"
#include "meta/Version.h"
#include "meta/VersionList.h"
#include "minecraft/Component.h"
#include "net/ApiRequest.h"
#include "net/NetJob.h"

namespace {
constexpr auto OUTLANDS_MAVEN_BASE = "https://maven.outlands.top/releases/top/outlands/outlands/";
constexpr auto OUTLANDS_GITHUB_BASE = "https://github.com/Project-Outlands/Outlands/releases/download/";
constexpr auto CLEANROOM_MINECRAFT_VERSION = "1.12.2";
constexpr auto CLEANROOM_MAVEN_METADATA =
    "https://repo.cleanroommc.com/releases/com/cleanroommc/cleanroom/maven-metadata.xml";
constexpr auto CLEANROOM_MAVEN_BASE = "https://repo.cleanroommc.com/releases/com/cleanroommc/cleanroom/";
constexpr auto CLEANROOM_GITHUB_RELEASE_BASE = "https://github.com/CleanroomMC/Cleanroom/releases/download/";
QStringList packageUrls(const QString& uid, const QString& version)
{
    if (uid == QLatin1String(Meta::Cleanroom::outlandsUid)) {
        return { QString("%1%2/outlands-%2-mmc.zip").arg(OUTLANDS_MAVEN_BASE, version),
                 QString("%1%2/outlands-%2.zip").arg(OUTLANDS_GITHUB_BASE, version) };
    }
    // The 0.3 releases predate the Maven zip publication and use the old GitHub asset name.
    if (version.startsWith("0.3.")) {
        return { QString("%1%2/Cleanroom-MMC-instance-%2.zip").arg(CLEANROOM_GITHUB_RELEASE_BASE, version) };
    }
    return { QString("%1%2/cleanroom-%2.zip").arg(CLEANROOM_MAVEN_BASE, version) };
}

QString metaPath(const QString& filename)
{
    return QDir("meta").absoluteFilePath(filename);
}

bool writeFile(const QString& filename, const QByteArray& data)
{
    if (!FS::ensureFilePathExists(filename)) {
        return false;
    }

    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (file.write(data) != data.size()) {
        return false;
    }
    return file.commit();
}

bool writeJsonFile(const QString& filename, const QJsonDocument& doc)
{
    return writeFile(filename, doc.toJson(QJsonDocument::Indented));
}

QJsonArray cleanroomRequires()
{
    QJsonObject minecraft;
    minecraft.insert("uid", "net.minecraft");
    minecraft.insert("equals", CLEANROOM_MINECRAFT_VERSION);
    return { minecraft };
}

QString cleanroomVersionType(const QString& version)
{
    if (version.contains("-alpha", Qt::CaseInsensitive)) {
        return QStringLiteral("alpha");
    }
    if (version.contains("-beta", Qt::CaseInsensitive)) {
        return QStringLiteral("beta");
    }
    return QStringLiteral("release");
}

QDateTime parseLastUpdated(const QString& value)
{
    auto time = QDateTime::fromString(value, "yyyyMMddHHmmss");
    if (time.isValid()) {
        time.setTimeSpec(Qt::UTC);
        return time;
    }
    return QDateTime::currentDateTimeUtc();
}

bool validVersion(const QString& version)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.+\\-]{0,255}\\z"));
    return pattern.match(version).hasMatch() && !version.contains("..");
}

Result<QJsonDocument> makeListDocument(const QString& uid, const QByteArray& xmlData)
{
    QXmlStreamReader xml(xmlData);
    QString latest;
    QString lastUpdated;
    QStringList versions;

    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement()) {
            continue;
        }
        if (xml.name() == QLatin1String("latest")) {
            latest = xml.readElementText();
        } else if (xml.name() == QLatin1String("lastUpdated")) {
            lastUpdated = xml.readElementText();
        } else if (xml.name() == QLatin1String("version")) {
            const auto version = xml.readElementText();
            if (validVersion(version))
                versions.append(version);
        }
    }
    if (xml.hasError()) {
        return std::unexpected(QObject::tr("Failed to parse Maven metadata: %1").arg(xml.errorString()));
    }
    if (versions.isEmpty()) {
        return std::unexpected(QObject::tr("Maven metadata did not contain any versions."));
    }

    const auto baseTime = parseLastUpdated(lastUpdated);
    QJsonArray versionArray;
    for (int i = 0; i < versions.size(); ++i) {
        const auto& versionString = versions.at(i);
        QJsonObject version;
        version.insert("version", versionString);
        version.insert("type", cleanroomVersionType(versionString));
        version.insert("releaseTime", baseTime.addSecs(i - versions.size()).toString(Qt::ISODate));
        version.insert("requires", cleanroomRequires());
        version.insert("recommended", versionString == latest);
        versionArray.append(version);
    }

    QJsonObject root;
    root.insert("formatVersion", 1);
    root.insert("uid", uid);
    root.insert("name", Meta::Cleanroom::name(uid));
    root.insert("versions", versionArray);
    return QJsonDocument(root);
}

Result<> loadLocalJson(Meta::BaseEntity* entity)
{
    const auto filename = metaPath(entity->localFilename());
    TRY_INTO(const auto& data, Meta::readMetadataFile(filename))
    TRY(entity->parseBytes(data, filename))
    entity->setLoadStatus(Meta::BaseEntity::LoadStatus::Remote);
    return {};
}

Result<> parseAndCache(Meta::BaseEntity* entity, const QJsonDocument& doc)
{
    TRY(entity->parse(doc.object()))
    const auto path = metaPath(entity->localFilename());
    if (!writeJsonFile(path, doc))
        return std::unexpected(QObject::tr("Failed to write loader metadata cache: %1").arg(path));
    entity->setLoadStatus(Meta::BaseEntity::LoadStatus::Remote);
    return {};
}

class CleanroomListLoadTask : public Task {
   public:
    CleanroomListLoadTask(Meta::VersionList* list, Net::Mode mode) : m_list(list), m_mode(mode) {}

   private:
    void executeTask() override
    {
        const auto uid = m_list->uid();
        const auto name = Meta::Cleanroom::name(uid);
        setStatus(QObject::tr("Loading %1 versions").arg(name));
        if (QFile::exists(metaPath(m_list->localFilename()))) {
            const auto cached = loadLocalJson(m_list);
            if (m_mode == Net::Mode::Offline) {
                if (cached)
                    emitSucceeded();
                else
                    emitFailed(cached.error());
                return;
            }
            if (!cached)
                qWarning() << "Failed to load cached loader metadata:" << cached.error();
        } else if (m_mode == Net::Mode::Offline) {
            emitFailed(QObject::tr("Loader version metadata is not cached."));
            return;
        }

        auto pair = Net::ApiRequest::makeByteArray(QUrl(uid == QLatin1String(Meta::Cleanroom::outlandsUid)
                                                          ? QString(OUTLANDS_MAVEN_BASE) + "maven-metadata.xml"
                                                          : QString(CLEANROOM_MAVEN_METADATA)));
        m_response = pair.second;
        m_job.reset(new NetJob(QObject::tr("Download Loader version metadata"), APPLICATION->network()));
        m_job->addNetAction(pair.first);
        m_job->setAskRetry(false);
        connect(m_job.get(), &Task::succeeded, this, [this, uid] {
            const auto result = makeListDocument(uid, *m_response).and_then(
                [this](const QJsonDocument& doc) { return parseAndCache(m_list, doc); });
            if (!result)
                emitFailed(result.error());
            else
                emitSucceeded();
        });
        connect(m_job.get(), &Task::failed, this, [this](const QString& reason) { emitFailed(reason); });
        connect(m_job.get(), &Task::progress, this, &Task::setProgress);
        m_job->start();
    }

    bool abort() override { return m_job ? m_job->abort() : Task::abort(); }

    Meta::VersionList* m_list = nullptr;
    Net::Mode m_mode;
    QByteArray* m_response = nullptr;
    NetJob::Ptr m_job;
};

struct CleanroomPackage {
    QJsonArray components;
    QMap<QString, QJsonObject> patches;
    QMap<QString, QByteArray> localLibraries;
};

Result<QByteArray> readArchiveFile(MMCZip::ArchiveReader& archive, const QString& path)
{
    auto file = archive.goToFile(path);
    if (!file) {
        return std::unexpected(QObject::tr("Instance package does not contain %1.").arg(path));
    }

    int readStatus = 0;
    auto data = file->readAll(&readStatus);
    if (readStatus < 0 || data.isEmpty()) {
        return std::unexpected(QObject::tr("Failed to read %1 from the Instance package.").arg(path));
    }
    return data;
}

Result<QJsonObject> readArchiveJson(MMCZip::ArchiveReader& archive, const QString& path)
{
    TRY_INTO(const auto& data, readArchiveFile(archive, path))
    return Json::requireObject(data, path);
}

Result<CleanroomPackage> parseCleanroomPackage(const QString& uid, const QString& requestedVersion, const QString& zipPath)
{
    MMCZip::ArchiveReader archive(zipPath);
    TRY_INTO(const auto& packRoot, readArchiveJson(archive, QStringLiteral("mmc-pack.json")))
    const auto componentValues = packRoot.value("components");
    if (!componentValues.isArray()) {
        return std::unexpected(QObject::tr("Instance package has no valid component list."));
    }

    CleanroomPackage package;
    bool hasMinecraft = false;
    bool hasLwjgl3 = false;
    bool hasLoader = false;
    bool inheritsMinecraft = false;
    QSet<QString> seen;
    for (const auto& componentValue : componentValues.toArray()) {
        if (!componentValue.isObject()) {
            return std::unexpected(QObject::tr("Instance package contains an invalid component entry."));
        }

        auto component = componentValue.toObject();
        const auto packageUid = component.value("uid").toString();
        if (!validVersion(packageUid)) {
            return std::unexpected(QObject::tr("Instance package contains a component with an invalid UID."));
        }

        auto normalizedUid = packageUid;
        if (packageUid == QLatin1String("net.minecraftforge")) {
            normalizedUid = uid;
        }
        if (seen.contains(normalizedUid)) {
            return std::unexpected(QObject::tr("Instance package contains duplicate component %1.").arg(normalizedUid));
        }

        seen.insert(normalizedUid);
        const auto patchPath = QStringLiteral("patches/%1.json").arg(packageUid);
        // New Cleanroom packs inherit the stock Minecraft component and override
        // its org.lwjgl dependency with a version 3 patch under the original UID.
        if (uid == QLatin1String(Meta::Cleanroom::uid) && packageUid == "net.minecraft"
            && component.value("version").toString() == CLEANROOM_MINECRAFT_VERSION && !archive.goToFile(patchPath)) {
            hasMinecraft = inheritsMinecraft = true;
            package.components.append(component);
            continue;
        }
        TRY_INTO(auto& patch, readArchiveJson(archive, patchPath))
        component.insert("uid", normalizedUid);
        patch.insert("uid", normalizedUid);

        if (normalizedUid == uid) {
            const auto packageVersion = component.value("version").toString();
            if (packageVersion != requestedVersion) {
                return std::unexpected(QObject::tr("Instance package version %1 does not match requested version %2.")
                                    .arg(packageVersion, requestedVersion));
            }
            component.insert("cachedName", Meta::Cleanroom::name(uid));
            patch.insert("name", Meta::Cleanroom::name(uid));
            patch.insert("type", cleanroomVersionType(requestedVersion));
            for (const auto& value : patch.value("libraries").toArray()) {
                const auto lib = value.toObject();
                if (lib.value("MMC-hint").toString() != "local")
                    continue;
                const auto parts = lib.value("name").toString().split(':');
                if (parts.size() != 3 || !validVersion(parts[1]) || parts[2] != "999999.0-empty")
                    return std::unexpected(QObject::tr("Invalid loader placeholder library."));
                const auto name = parts[1] + "-" + parts[2] + ".jar";
                TRY_INTO(const auto& bytes, readArchiveFile(archive, "libraries/" + name))
                package.localLibraries.insert(name, bytes);
            }
            hasLoader = true;
        } else if (normalizedUid == QLatin1String("net.minecraft")) {
            hasMinecraft = true;
        } else if (normalizedUid == QLatin1String("org.lwjgl3") ||
                   (uid == QLatin1String(Meta::Cleanroom::uid) && normalizedUid == "org.lwjgl"
                    && patch.value("version").toString().startsWith("3."))) {
            hasLwjgl3 = true;
        }

        package.components.append(component);
        package.patches.insert(normalizedUid, patch);
    }

    if (!hasMinecraft || !hasLwjgl3 || !hasLoader || (inheritsMinecraft && !package.patches.contains("org.lwjgl"))) {
        return std::unexpected(QObject::tr("Instance package is missing its Minecraft, LWJGL 3, or loader component."));
    }
    return package;
}

class PackageDownloadTask : public Task {
   public:
    PackageDownloadTask(QString uid, QString version, QString& archivePath)
        : m_uid(std::move(uid)), m_version(std::move(version)), m_archivePath(archivePath)
    {}

   private:
    void executeTask() override
    {
        if (!Meta::Cleanroom::isUid(m_uid) || !validVersion(m_version)) {
            emitFailed(QObject::tr("Invalid loader or package version."));
            return;
        }

        m_archivePath = QDir("cache").absoluteFilePath(QStringLiteral("loader-packs/%1/%2.zip").arg(m_uid, m_version));
        setAbortable(true);
        setStatus(QObject::tr("Loading %1 %2 package").arg(Meta::Cleanroom::name(m_uid), m_version));
        if (QFile::exists(m_archivePath)) {
            auto cached = parseCleanroomPackage(m_uid, m_version, m_archivePath);
            if (cached) {
                m_package = std::move(*cached);
                emitSucceeded();
                return;
            }
            qWarning() << "Failed to read cached loader package:" << cached.error();
        }

        m_urls = packageUrls(m_uid, m_version);
        downloadNext({});
    }

    void downloadNext(const QString& lastError)
    {
        if (m_urls.isEmpty()) {
            emitFailed(lastError);
            return;
        }

        auto pair = Net::ApiRequest::makeByteArray(QUrl(m_urls.takeFirst()));
        auto job = makeShared<NetJob>(QObject::tr("Download %1 package").arg(Meta::Cleanroom::name(m_uid)), APPLICATION->network());
        job->addNetAction(pair.first);
        job->setAskRetry(false);
        connect(job.get(), &Task::progress, this, &Task::setProgress);
        connect(job.get(), &Task::aborted, this, [this] { emitAborted(); });
        connect(job.get(), &Task::failed, this, &PackageDownloadTask::downloadNext, Qt::QueuedConnection);
        connect(job.get(), &Task::succeeded, this, [this, response = pair.second] {
            QTemporaryFile zip(QDir::temp().filePath("luna-loader-XXXXXX.zip"));
            if (!zip.open() || zip.write(*response) != response->size() || !zip.flush()) {
                emitFailed(QObject::tr("Failed to write the temporary loader package."));
                return;
            }
            zip.close();
            auto parsed = parseCleanroomPackage(m_uid, m_version, zip.fileName());
            if (!parsed) {
                const auto reason = parsed.error();
                QMetaObject::invokeMethod(this, [this, reason] { downloadNext(reason); }, Qt::QueuedConnection);
                return;
            }
            if (!writeFile(m_archivePath, *response)) {
                emitFailed(QObject::tr("Failed to cache the loader package."));
                return;
            }
            m_package = std::move(*parsed);
            emitSucceeded();
        });
        m_job = job;
        job->start();
    }

   public:
    bool abort() override { return m_job && m_job->abort(); }
    const CleanroomPackage& package() const { return m_package; }

   private:
    CleanroomPackage m_package;
    QString m_uid;
    QString m_version;
    QString& m_archivePath;
    QStringList m_urls;
    NetJob::Ptr m_job;
};

struct FileBackup {
    QString path;
    bool existed = false;
    QByteArray data;
};

Result<FileBackup> backupFile(const QString& path)
{
    if (!QFile::exists(path))
        return FileBackup{ path, false, {} };
    TRY_INTO(const auto& data, Meta::readMetadataFile(path))
    return FileBackup{ path, true, data };
}

void restoreFiles(const QList<FileBackup>& backups)
{
    for (auto it = backups.crbegin(); it != backups.crend(); ++it) {
        bool restored = false;
        if (it->existed) {
            restored = writeFile(it->path, it->data);
        } else {
            restored = !QFile::exists(it->path) || QFile::remove(it->path);
        }
        if (!restored) {
            qCritical() << "Failed to restore loader update backup:" << it->path;
        }
    }
}

Result<> applyCleanroomPackage(const QString& instanceRoot, const QString& loaderUid, const CleanroomPackage& package)
{
    const auto packPath = FS::PathCombine(instanceRoot, "mmc-pack.json");
    TRY_INTO(const auto& packData, Meta::readMetadataFile(packPath))
    TRY_INTO(auto& packRoot, Json::requireObject(packData, packPath))
    const auto currentComponentValue = packRoot.value("components");
    if (!currentComponentValue.isArray()) {
        return std::unexpected(QObject::tr("Instance has no valid component list."));
    }

    QMap<QString, QJsonObject> incomingComponents;
    QStringList incomingOrder;
    for (const auto& componentValue : package.components) {
        const auto component = componentValue.toObject();
        const auto componentUid = component.value("uid").toString();
        incomingComponents.insert(componentUid, component);
        incomingOrder.append(componentUid);
    }

    const auto conflicts = Component::KNOWN_MODLOADERS.value(loaderUid).knownConflictingComponents;
    QJsonArray mergedComponents;
    auto patches = package.patches;
    QSet<QString> replacedComponents;
    for (const auto& componentValue : currentComponentValue.toArray()) {
        if (!componentValue.isObject()) {
            return std::unexpected(QObject::tr("Instance contains an invalid component entry."));
        }

        const auto currentComponent = componentValue.toObject();
        const auto storedUid = currentComponent.value("uid").toString();
        const auto currentUid = Meta::Cleanroom::effectiveUid(currentComponent, FS::PathCombine(instanceRoot, "patches", storedUid + ".json"));
        if (currentUid == QLatin1String("net.minecraft") && currentComponent.value("version").toString() != CLEANROOM_MINECRAFT_VERSION)
            return std::unexpected(QObject::tr("%1 requires Minecraft %2.").arg(Meta::Cleanroom::name(loaderUid), CLEANROOM_MINECRAFT_VERSION));
        if (conflicts.contains(currentUid) && !currentComponent.value("disabled").toBool())
            return std::unexpected(QObject::tr("%1 conflicts with the installed component %2.").arg(Meta::Cleanroom::name(loaderUid), currentUid));
        if (currentUid == "org.lwjgl" && !incomingComponents.contains(currentUid))
            continue;
        if (currentUid == "org.lwjgl3" && incomingComponents.contains("org.lwjgl"))
            continue;
        if (currentUid == "net.minecraft" && !patches.contains(currentUid)) {
            mergedComponents.append(currentComponent);
            replacedComponents.insert(currentUid);
            continue;
        }

        if (incomingComponents.contains(currentUid)) {
            auto replacement = incomingComponents.value(currentUid);
            if (currentUid != storedUid) {
                // Match by loader identity but update the original Prism-compatible patch in place.
                if (!patches.contains(currentUid) || patches.contains(storedUid))
                    return std::unexpected(QObject::tr("Ambiguous loader patch for %1.").arg(currentUid));
                auto patch = patches.take(currentUid);
                patch.insert("uid", storedUid);
                patches.insert(storedUid, patch);
                replacement.insert("uid", storedUid);
                replacement.insert("lunaLoaderUid", currentUid);
            }
            if (currentUid == loaderUid && currentComponent.value("disabled").toBool()) {
                replacement.insert("disabled", true);
            }
            if (!replacedComponents.contains(currentUid)) {
                mergedComponents.append(replacement);
                replacedComponents.insert(currentUid);
            }
        } else {
            mergedComponents.append(currentComponent);
        }
    }
    for (const auto& uid : incomingOrder) {
        if (!replacedComponents.contains(uid)) {
            mergedComponents.append(incomingComponents.value(uid));
        }
    }
    packRoot.insert("components", mergedComponents);

    QList<FileBackup> backups;
    backups.append(FileBackup{ packPath, true, packData });
    for (auto it = patches.cbegin(); it != patches.cend(); ++it) {
        TRY_INTO(const auto& backup, backupFile(FS::PathCombine(instanceRoot, "patches", it.key() + ".json")))
        backups.append(backup);
    }
    const auto legacyLwjglPatch = FS::PathCombine(instanceRoot, "patches", "org.lwjgl.json");
    if (!patches.contains(QStringLiteral("org.lwjgl"))) {
        TRY_INTO(const auto& backup, backupFile(legacyLwjglPatch))
        backups.append(backup);
    }

    for (auto it = package.localLibraries.cbegin(); it != package.localLibraries.cend(); ++it) {
        TRY_INTO(const auto& backup, backupFile(FS::PathCombine(instanceRoot, "libraries", it.key())))
        backups.append(backup);
    }
    auto writeChanges = [&]() -> Result<> {
        for (auto it = package.localLibraries.cbegin(); it != package.localLibraries.cend(); ++it) {
            const auto path = FS::PathCombine(instanceRoot, "libraries", it.key());
            if (!writeFile(path, it.value()))
                return std::unexpected(QObject::tr("Failed to write %1.").arg(path));
        }
        for (auto it = patches.cbegin(); it != patches.cend(); ++it) {
            const auto path = FS::PathCombine(instanceRoot, "patches", it.key() + ".json");
            if (!writeJsonFile(path, QJsonDocument(it.value()))) {
                return std::unexpected(QObject::tr("Failed to write %1.").arg(path));
            }
        }
        if (!writeJsonFile(packPath, QJsonDocument(packRoot))) {
            return std::unexpected(QObject::tr("Failed to write %1.").arg(packPath));
        }
        if (!patches.contains("org.lwjgl") && QFile::exists(legacyLwjglPatch) && !QFile::remove(legacyLwjglPatch)) {
            return std::unexpected(QObject::tr("Failed to remove obsolete patch %1.").arg(legacyLwjglPatch));
        }
        return {};
    };
    auto result = writeChanges();
    if (!result)
        restoreFiles(backups);
    return result;
}

class CleanroomVersionLoadTask : public Task {
   public:
    CleanroomVersionLoadTask(Meta::Version* version, Net::Mode mode) : m_version(version), m_mode(mode) {}

   private:
    void executeTask() override
    {
        const auto uid = m_version->uid();
        setStatus(QObject::tr("Loading %1 %2").arg(Meta::Cleanroom::name(uid), m_version->version()));
        if (QFile::exists(metaPath(m_version->localFilename()))) {
            const auto cached = loadLocalJson(m_version);
            if (m_mode == Net::Mode::Offline) {
                if (cached)
                    emitSucceeded();
                else
                    emitFailed(cached.error());
                return;
            }
            if (!cached)
                qWarning() << "Failed to load cached loader metadata:" << cached.error();
        } else if (m_mode == Net::Mode::Offline) {
            emitFailed(QObject::tr("%1 %2 metadata is not cached.").arg(Meta::Cleanroom::name(uid), m_version->version()));
            return;
        }

        m_job = makeShared<PackageDownloadTask>(uid, m_version->version(), std::ref(m_archivePath));
        connect(m_job.get(), &Task::succeeded, this, [this, uid] {
            const QJsonDocument doc(m_job->package().patches.value(uid));
            if (auto result = parseAndCache(m_version, doc); !result)
                emitFailed(result.error());
            else
                emitSucceeded();
        });
        connect(m_job.get(), &Task::failed, this, [this](const QString& reason) { emitFailed(reason); });
        connect(m_job.get(), &Task::progress, this, &Task::setProgress);
        connect(m_job.get(), &Task::status, this, &Task::setStatus);
        connect(m_job.get(), &Task::aborted, this, [this] { emitAborted(); });
        setAbortable(true);
        m_job->start();
    }

    bool abort() override { return m_job ? m_job->abort() : Task::abort(); }

    Meta::Version* m_version = nullptr;
    Net::Mode m_mode;
    QString m_archivePath;
    shared_qobject_ptr<PackageDownloadTask> m_job;
};

class CleanroomInstanceUpdateTask : public Task {
   public:
    CleanroomInstanceUpdateTask(QString instanceRoot, QString uid, QString version)
        : m_instanceRoot(std::move(instanceRoot)), m_uid(std::move(uid)), m_version(std::move(version))
    {}

   private:
    void executeTask() override
    {
        m_job = makeShared<PackageDownloadTask>(m_uid, m_version, std::ref(m_archivePath));
        connect(m_job.get(), &Task::succeeded, this, [this] {
            setStatus(QObject::tr("Updating %1 to %2").arg(Meta::Cleanroom::name(m_uid), m_version));
            if (auto result = applyCleanroomPackage(m_instanceRoot, m_uid, m_job->package()); !result)
                emitFailed(result.error());
            else
                emitSucceeded();
        });
        connect(m_job.get(), &Task::failed, this, [this](const QString& reason) { emitFailed(reason); });
        connect(m_job.get(), &Task::progress, this, &Task::setProgress);
        connect(m_job.get(), &Task::status, this, &Task::setStatus);
        connect(m_job.get(), &Task::aborted, this, [this] { emitAborted(); });
        setAbortable(true);
        m_job->start();
    }

    bool abort() override { return m_job ? m_job->abort() : Task::abort(); }

    QString m_instanceRoot;
    QString m_uid;
    QString m_version;
    QString m_archivePath;
    shared_qobject_ptr<PackageDownloadTask> m_job;
};
}  // namespace

namespace Meta::Cleanroom {
bool isUid(const QString& componentUid)
{
    return componentUid == QLatin1String(uid) || componentUid == QLatin1String(outlandsUid);
}

QString effectiveUid(const QJsonObject& component, const QString& patchPath)
{
    const auto stored = component.value("uid").toString();
    const auto marker = component.value("lunaLoaderUid").toString();
    if (stored == QLatin1String("net.minecraftforge") && isUid(marker) && QFileInfo::exists(patchPath))
        return marker;
    return stored;
}

QString name(const QString& componentUid)
{
    return componentUid == QLatin1String(outlandsUid) ? QStringLiteral("Outlands") : QStringLiteral("Cleanroom");
}

Task::Ptr downloadPackageTask(const QString& componentUid, const QString& version, QString& archivePath)
{
    return makeShared<PackageDownloadTask>(componentUid, version, std::ref(archivePath));
}

bool normalizeInstance(const QString& root)
{
    const auto packPath = FS::PathCombine(root, "mmc-pack.json");
    QFile packFile(packPath);
    if (!packFile.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonParseError packError;
    const auto packData = packFile.readAll();
    packFile.close();
    auto packDocument = QJsonDocument::fromJson(packData, &packError);
    if (packError.error != QJsonParseError::NoError || !packDocument.isObject()) {
        return false;
    }

    return normalizeInstance(root, packDocument);
}

bool normalizeInstance(const QString& root, QJsonDocument& packDocument)
{
    constexpr auto legacyUid = "net.minecraftforge";
    const auto packPath = FS::PathCombine(root, "mmc-pack.json");
    auto packRoot = packDocument.object();
    auto components = packRoot.value("components").toArray();
    const bool overwrite = APPLICATION_DYN && APPLICATION->settings()->get("OverwriteForgeUid").toBool();
    qsizetype index = -1;
    QString sourceUid;
    for (qsizetype i = 0; i < components.size(); ++i) {
        const auto candidate = components.at(i).toObject().value("uid").toString();
        if (!isUid(candidate) && candidate != QLatin1String(legacyUid))
            continue;
        if (index >= 0)
            return false; // Ambiguous profile, never merge two loader components.
        sourceUid = candidate;
        index = i;
    }
    if (index < 0 || (overwrite && isUid(sourceUid)))
        return false;

    const auto patchesDir = FS::PathCombine(root, "patches");
    const auto sourcePath = FS::PathCombine(patchesDir, sourceUid + ".json");
    QFile patchFile(sourcePath);
    if (!patchFile.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonParseError patchError;
    const auto patchData = patchFile.readAll();
    patchFile.close();
    auto patchDocument = QJsonDocument::fromJson(patchData, &patchError);
    if (patchError.error != QJsonParseError::NoError || !patchDocument.isObject()) {
        return false;
    }

    auto patchRoot = patchDocument.object();
    auto component = components.at(index).toObject();
    const auto componentName = component.value("cachedName").toString();
    const auto patchName = patchRoot.value("name").toString();
    const auto patchUid = patchRoot.value("uid").toString();
    if (!patchUid.isEmpty() && patchUid != sourceUid)
        return false;
    QString normalizedUid = effectiveUid(component, sourcePath);
    if (!isUid(normalizedUid))
        normalizedUid.clear();
    const auto identifies = [&](const QString& candidate) {
        return componentName.compare(candidate, Qt::CaseInsensitive) == 0 || patchName.compare(candidate, Qt::CaseInsensitive) == 0;
    };
    for (const auto& library : patchRoot.value("libraries").toArray()) {
        const auto coordinate = library.toObject().value("name").toString();
        if (coordinate.startsWith("top.outlands:outlands:")) {
            normalizedUid = QLatin1String(outlandsUid);
            break;
        }
        if (coordinate.startsWith("com.cleanroommc:cleanroom:"))
            normalizedUid = QLatin1String(uid);
    }
    if (identifies(QStringLiteral("Outlands")))
        normalizedUid = QLatin1String(outlandsUid);
    if (normalizedUid.isEmpty() && identifies(QStringLiteral("Cleanroom")))
        normalizedUid = QLatin1String(uid);
    if (normalizedUid.isEmpty())
        return false;

    if (isUid(sourceUid))
        normalizedUid = sourceUid;
    const QString targetUid = overwrite ? normalizedUid : QString::fromLatin1(legacyUid);
    if (overwrite)
        component.remove("lunaLoaderUid");
    else
        component.insert("lunaLoaderUid", normalizedUid);
    if (sourceUid == targetUid) {
        if (component == components.at(index).toObject())
            return false;
        components.replace(index, component);
        packRoot.insert("components", components);
        if (!writeJsonFile(packPath, QJsonDocument(packRoot)))
            return false;
        packDocument.setObject(packRoot);
        return true;
    }

    component.insert("uid", targetUid);
    component.insert("cachedName", name(normalizedUid));
    components.replace(index, component);
    packRoot.insert("components", components);
    patchRoot.insert("uid", targetUid);
    if (overwrite)
        patchRoot.insert("name", name(normalizedUid));
    const auto targetPath = FS::PathCombine(patchesDir, targetUid + ".json");
    // Never replace an unrelated patch. An identical one may remain after an interrupted migration.
    QFile target(targetPath);
    const bool exists = target.exists();
    if (exists) {
        if (!target.open(QIODevice::ReadOnly) || QJsonDocument::fromJson(target.readAll()).object() != patchRoot) {
            qWarning() << "Loader migration conflict:" << targetPath;
            return false;
        }
        target.close();
    } else if (!writeJsonFile(targetPath, QJsonDocument(patchRoot))) {
        return false;
    }
    if (!writeJsonFile(packPath, QJsonDocument(packRoot))) {
        if (!exists)
            QFile::remove(targetPath);
        return false;
    }
    packDocument.setObject(packRoot);
    if (!QFile::remove(sourcePath))
        qWarning() << "Could not remove previous loader patch:" << sourcePath;
    return true;
}

Task::Ptr loadVersionListTask(VersionList* list, Net::Mode mode)
{
    return makeShared<CleanroomListLoadTask>(list, mode);
}

Task::Ptr loadVersionTask(Version* version, Net::Mode mode)
{
    return makeShared<CleanroomVersionLoadTask>(version, mode);
}

Task::Ptr updateInstanceTask(const QString& instanceRoot, const QString& componentUid, const QString& version)
{
    return makeShared<CleanroomInstanceUpdateTask>(instanceRoot, componentUid, version);
}
}  // namespace Meta::Cleanroom
