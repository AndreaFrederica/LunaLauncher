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
#include "Exception.h"
#include "FileSystem.h"
#include "Json.h"
#include "archive/ArchiveReader.h"
#include "meta/BaseEntity.h"
#include "meta/Version.h"
#include "meta/VersionList.h"
#include "minecraft/Component.h"
#include "net/ApiDownload.h"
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

QJsonDocument makeListDocument(const QString& uid, const QByteArray& xmlData)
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
        throw Exception(QObject::tr("Failed to parse Maven metadata: %1").arg(xml.errorString()));
    }
    if (versions.isEmpty()) {
        throw Exception(QObject::tr("Maven metadata did not contain any versions."));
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

void loadLocalJson(Meta::BaseEntity* entity)
{
    const auto filename = metaPath(entity->localFilename());
    const auto doc = Json::requireDocument(FS::read(filename), filename);
    entity->parse(Json::requireObject(doc, filename));
    entity->setLoadStatus(Meta::BaseEntity::LoadStatus::Remote);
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
            try {
                loadLocalJson(m_list);
                if (m_mode == Net::Mode::Offline) {
                    emitSucceeded();
                    return;
                }
            } catch (const Exception& e) {
                qWarning() << "Failed to load cached loader version list:" << e.cause();
            }
        } else if (m_mode == Net::Mode::Offline) {
            emitFailed(QObject::tr("Loader version metadata is not cached."));
            return;
        }

        auto pair = Net::ApiDownload::makeByteArray(QUrl(uid == QLatin1String(Meta::Cleanroom::outlandsUid)
                                                          ? QString(OUTLANDS_MAVEN_BASE) + "maven-metadata.xml"
                                                          : QString(CLEANROOM_MAVEN_METADATA)));
        m_response = pair.second;
        m_job.reset(new NetJob(QObject::tr("Download Loader version metadata"), APPLICATION->network()));
        m_job->addNetAction(pair.first);
        m_job->setAskRetry(false);
        connect(m_job.get(), &Task::succeeded, this, [this, uid] {
            try {
                const auto doc = makeListDocument(uid, *m_response);
                const auto path = metaPath(m_list->localFilename());
                if (!writeJsonFile(path, doc)) {
                    throw Exception(QObject::tr("Failed to write Loader version metadata cache."));
                }
                m_list->parse(doc.object());
                m_list->setLoadStatus(Meta::BaseEntity::LoadStatus::Remote);
                emitSucceeded();
            } catch (const Exception& e) {
                emitFailed(e.cause());
            }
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
};

QByteArray readArchiveFile(MMCZip::ArchiveReader& archive, const QString& path)
{
    auto file = archive.goToFile(path);
    if (!file) {
        throw Exception(QObject::tr("Instance package does not contain %1.").arg(path));
    }

    int readStatus = 0;
    auto data = file->readAll(&readStatus);
    if (readStatus < 0 || data.isEmpty()) {
        throw Exception(QObject::tr("Failed to read %1 from the Instance package.").arg(path));
    }
    return data;
}

QJsonObject readArchiveJson(MMCZip::ArchiveReader& archive, const QString& path)
{
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(readArchiveFile(archive, path), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        throw Exception(QObject::tr("Instance package contains invalid JSON in %1: %2").arg(path, error.errorString()));
    }
    return document.object();
}

CleanroomPackage parseCleanroomPackage(const QString& uid, const QString& requestedVersion, const QString& zipPath)
{
    MMCZip::ArchiveReader archive(zipPath);
    const auto packRoot = readArchiveJson(archive, QStringLiteral("mmc-pack.json"));
    const auto componentValues = packRoot.value("components");
    if (!componentValues.isArray()) {
        throw Exception(QObject::tr("Instance package has no valid component list."));
    }

    CleanroomPackage package;
    bool hasMinecraft = false;
    bool hasLwjgl3 = false;
    bool hasLoader = false;
    for (const auto& componentValue : componentValues.toArray()) {
        if (!componentValue.isObject()) {
            throw Exception(QObject::tr("Instance package contains an invalid component entry."));
        }

        auto component = componentValue.toObject();
        const auto packageUid = component.value("uid").toString();
        if (!validVersion(packageUid)) {
            throw Exception(QObject::tr("Instance package contains a component with an invalid UID."));
        }

        auto normalizedUid = packageUid;
        if (packageUid == QLatin1String("net.minecraftforge")) {
            normalizedUid = uid;
        }
        if (package.patches.contains(normalizedUid)) {
            throw Exception(QObject::tr("Instance package contains duplicate component %1.").arg(normalizedUid));
        }

        auto patch = readArchiveJson(archive, QStringLiteral("patches/%1.json").arg(packageUid));
        component.insert("uid", normalizedUid);
        patch.insert("uid", normalizedUid);

        if (normalizedUid == uid) {
            const auto packageVersion = component.value("version").toString();
            if (packageVersion != requestedVersion) {
                throw Exception(QObject::tr("Instance package version %1 does not match requested version %2.")
                                    .arg(packageVersion, requestedVersion));
            }
            component.insert("cachedName", Meta::Cleanroom::name(uid));
            patch.insert("name", Meta::Cleanroom::name(uid));
            patch.insert("type", cleanroomVersionType(requestedVersion));
            hasLoader = true;
        } else if (normalizedUid == QLatin1String("net.minecraft")) {
            hasMinecraft = true;
        } else if (normalizedUid == QLatin1String("org.lwjgl3")) {
            hasLwjgl3 = true;
        }

        package.components.append(component);
        package.patches.insert(normalizedUid, patch);
    }

    if (!hasMinecraft || !hasLwjgl3 || !hasLoader) {
        throw Exception(QObject::tr("Instance package is missing its Minecraft, LWJGL 3, or loader component."));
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
            try {
                parseCleanroomPackage(m_uid, m_version, m_archivePath);
                emitSucceeded();
                return;
            } catch (const Exception& e) {
                qWarning() << "Failed to read cached loader package:" << e.cause();
            }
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

        auto pair = Net::ApiDownload::makeByteArray(QUrl(m_urls.takeFirst()));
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
            try {
                parseCleanroomPackage(m_uid, m_version, zip.fileName());
            } catch (const Exception& e) {
                const auto reason = e.cause();
                QMetaObject::invokeMethod(this, [this, reason] { downloadNext(reason); }, Qt::QueuedConnection);
                return;
            }
            if (!writeFile(m_archivePath, *response)) {
                emitFailed(QObject::tr("Failed to cache the loader package."));
                return;
            }
            emitSucceeded();
        });
        m_job = job;
        job->start();
    }

    bool abort() override { return m_job && m_job->abort(); }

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

FileBackup backupFile(const QString& path)
{
    FileBackup backup{ path, QFile::exists(path), {} };
    if (!backup.existed) {
        return backup;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        throw Exception(QObject::tr("Failed to back up %1: %2").arg(path, file.errorString()));
    }
    backup.data = file.readAll();
    return backup;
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

void applyCleanroomPackage(const QString& instanceRoot, const QString& loaderUid, const CleanroomPackage& package)
{
    const auto packPath = FS::PathCombine(instanceRoot, "mmc-pack.json");
    QFile packFile(packPath);
    if (!packFile.open(QIODevice::ReadOnly)) {
        throw Exception(QObject::tr("Failed to read %1: %2").arg(packPath, packFile.errorString()));
    }

    QJsonParseError error;
    const auto packData = packFile.readAll();
    packFile.close();
    auto packDocument = QJsonDocument::fromJson(packData, &error);
    if (error.error != QJsonParseError::NoError || !packDocument.isObject()) {
        throw Exception(QObject::tr("Failed to parse %1: %2").arg(packPath, error.errorString()));
    }

    auto packRoot = packDocument.object();
    const auto currentComponentValue = packRoot.value("components");
    if (!currentComponentValue.isArray()) {
        throw Exception(QObject::tr("Instance has no valid component list."));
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
    QSet<QString> replacedComponents;
    for (const auto& componentValue : currentComponentValue.toArray()) {
        if (!componentValue.isObject()) {
            throw Exception(QObject::tr("Instance contains an invalid component entry."));
        }

        const auto currentComponent = componentValue.toObject();
        const auto currentUid = currentComponent.value("uid").toString();
        if (currentUid == QLatin1String("net.minecraft") && currentComponent.value("version").toString() != CLEANROOM_MINECRAFT_VERSION)
            throw Exception(QObject::tr("%1 requires Minecraft %2.").arg(Meta::Cleanroom::name(loaderUid), CLEANROOM_MINECRAFT_VERSION));
        if (conflicts.contains(currentUid) && !currentComponent.value("disabled").toBool())
            throw Exception(QObject::tr("%1 conflicts with the installed component %2.").arg(Meta::Cleanroom::name(loaderUid), currentUid));
        if (currentUid == QLatin1String("org.lwjgl")) {
            continue;
        }

        if (incomingComponents.contains(currentUid)) {
            auto replacement = incomingComponents.value(currentUid);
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
    backups.append(backupFile(packPath));
    for (auto it = package.patches.cbegin(); it != package.patches.cend(); ++it) {
        backups.append(backupFile(FS::PathCombine(instanceRoot, "patches", it.key() + ".json")));
    }
    const auto legacyLwjglPatch = FS::PathCombine(instanceRoot, "patches", "org.lwjgl.json");
    if (!package.patches.contains(QStringLiteral("org.lwjgl"))) {
        backups.append(backupFile(legacyLwjglPatch));
    }

    try {
        for (auto it = package.patches.cbegin(); it != package.patches.cend(); ++it) {
            const auto path = FS::PathCombine(instanceRoot, "patches", it.key() + ".json");
            if (!writeJsonFile(path, QJsonDocument(it.value()))) {
                throw Exception(QObject::tr("Failed to write %1.").arg(path));
            }
        }
        if (!writeJsonFile(packPath, QJsonDocument(packRoot))) {
            throw Exception(QObject::tr("Failed to write %1.").arg(packPath));
        }
        if (QFile::exists(legacyLwjglPatch) && !QFile::remove(legacyLwjglPatch)) {
            throw Exception(QObject::tr("Failed to remove obsolete patch %1.").arg(legacyLwjglPatch));
        }
    } catch (const Exception&) {
        restoreFiles(backups);
        throw;
    }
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
            try {
                loadLocalJson(m_version);
                if (m_mode == Net::Mode::Offline) {
                    emitSucceeded();
                    return;
                }
            } catch (const Exception& e) {
                qWarning() << "Failed to load cached loader version:" << e.cause();
            }
        } else if (m_mode == Net::Mode::Offline) {
            emitFailed(QObject::tr("%1 %2 metadata is not cached.").arg(Meta::Cleanroom::name(uid), m_version->version()));
            return;
        }

        m_job = makeShared<PackageDownloadTask>(uid, m_version->version(), std::ref(m_archivePath));
        connect(m_job.get(), &Task::succeeded, this, [this, uid] {
            try {
                const auto package = parseCleanroomPackage(uid, m_version->version(), m_archivePath);
                const QJsonDocument doc(package.patches.value(uid));
                const auto path = metaPath(m_version->localFilename());
                if (!writeJsonFile(path, doc)) {
                    throw Exception(QObject::tr("Failed to write loader metadata cache."));
                }
                m_version->parse(doc.object());
                m_version->setLoadStatus(Meta::BaseEntity::LoadStatus::Remote);
                emitSucceeded();
            } catch (const Exception& e) {
                emitFailed(e.cause());
            }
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
    Task::Ptr m_job;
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
            try {
                setStatus(QObject::tr("Updating %1 to %2").arg(Meta::Cleanroom::name(m_uid), m_version));
                applyCleanroomPackage(m_instanceRoot, m_uid, parseCleanroomPackage(m_uid, m_version, m_archivePath));
                emitSucceeded();
            } catch (const Exception& e) {
                emitFailed(e.cause());
            }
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
    Task::Ptr m_job;
};
}  // namespace

namespace Meta::Cleanroom {
bool isUid(const QString& componentUid)
{
    return componentUid == QLatin1String(uid) || componentUid == QLatin1String(outlandsUid);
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
    constexpr auto legacyUid = "net.minecraftforge";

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

    auto packRoot = packDocument.object();
    auto components = packRoot.value("components").toArray();
    qsizetype legacyComponentIndex = -1;
    for (qsizetype i = 0; i < components.size(); ++i) {
        const auto component = components.at(i).toObject();
        const auto componentUid = component.value("uid").toString();
        if (isUid(componentUid)) {
            return false;
        }
        if (componentUid == QLatin1String(legacyUid)) {
            legacyComponentIndex = i;
        }
    }
    if (legacyComponentIndex < 0) {
        return false;
    }

    const auto patchesDir = FS::PathCombine(root, "patches");
    const auto legacyPatchPath = FS::PathCombine(patchesDir, "net.minecraftforge.json");

    QFile patchFile(legacyPatchPath);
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
    auto component = components.at(legacyComponentIndex).toObject();
    const auto componentName = component.value("cachedName").toString();
    const auto patchName = patchRoot.value("name").toString();
    QString normalizedUid;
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

    component.insert("uid", normalizedUid);
    component.insert("cachedName", name(normalizedUid));
    components.replace(legacyComponentIndex, component);
    packRoot.insert("components", components);

    patchRoot.insert("uid", normalizedUid);
    patchRoot.insert("name", name(normalizedUid));
    const auto normalizedPatchPath = FS::PathCombine(patchesDir, normalizedUid + ".json");

    // Write the new patch before switching the component UID so the instance
    // remains loadable if either atomic save fails.
    if (!writeJsonFile(normalizedPatchPath, QJsonDocument(patchRoot))) {
        return false;
    }
    if (!writeJsonFile(packPath, QJsonDocument(packRoot))) {
        return false;
    }

    QFile::remove(legacyPatchPath);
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
