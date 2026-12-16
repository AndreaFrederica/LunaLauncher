/* Copyright 2015-2021 MultiMC Contributors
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

#include "BaseEntity.h"

#include "FileSystem.h"
#include "Json.h"
#include "modplatform/helpers/HashUtils.h"
#include "net/ApiRequest.h"
#include "net/ChecksumValidator.h"
#include "net/HttpMetaCache.h"
#include "net/Mode.h"
#include "net/NetJob.h"
#include "Version.h"

#include "Application.h"
#include "settings/SettingsObject.h"
#include "BuildConfig.h"
#include "tasks/Task.h"
#include "minecraft/auth/LocalYggdrasil.h"

namespace Meta {

class ParsingValidator : public Net::Validator {
   public: /* con/des */
    ParsingValidator(BaseEntity* entity) : m_entity(entity) {};
    virtual ~ParsingValidator() = default;

   public: /* methods */
    void init() override { m_data.clear(); }
    void write(const QByteArray& data) override { m_data.append(data); }
    void abort() override { m_data.clear(); }
    Result<> validate() override
    {
        return m_entity->parseBytes(m_data, m_entity->localFilename());
    }

   private: /* data */
    QByteArray m_data;
    BaseEntity* m_entity;
};

Result<QByteArray> readMetadataFile(const QString& filename)
{
    // FS::read still throws on Luna. Keep that boundary out of metadata parsers.
    try {
        return FS::read(filename);
    } catch (const FS::FileSystemException& e) {
        return std::unexpected(e.cause());
    }
}

Result<> BaseEntity::parseBytes(const QByteArray& data, const QString& filename)
{
    TRY_INTO(const auto& obj, Json::requireObject(data, filename))
    if (auto result = parse(obj); !result)
        return std::unexpected(QStringLiteral("Unable to parse %1: %2").arg(filename, result.error()));
    return {};
}

QUrl BaseEntity::url() const
{
    return LocalYggdrasil::instance().metadataUrl(sourceUrl());
}

QUrl BaseEntity::sourceUrl() const
{
    auto s = APPLICATION->settings();
    QString metaOverride = s->get("MetaURLOverride").toString();

    if (metaOverride.isEmpty()) {
        metaOverride = BuildConfig.META_URL;
    }
    return QUrl(metaOverride).resolved(localFilename());
}

Task::Ptr BaseEntity::loadTask(Net::Mode mode, bool forceReload)
{
    if (m_task && m_task->isRunning()) {
        return m_task;
    }
    m_task.reset(new BaseEntityLoadTask(this, mode, forceReload));
    return m_task;
}

bool BaseEntity::isLoaded() const
{
    // consider it loaded only if the main hash is either empty and was remote loadded or the hashes match and was loaded
    return m_sha256.isEmpty() ? m_load_status == LoadStatus::Remote : m_load_status != LoadStatus::NotLoaded && m_sha256 == m_file_sha256;
}

void BaseEntity::setSha256(QString sha256)
{
    m_sha256 = sha256;
}

void BaseEntity::setLoadStatus(LoadStatus status)
{
    m_load_status = status;
}

BaseEntity::LoadStatus BaseEntity::status() const
{
    return m_load_status;
}

BaseEntityLoadTask::BaseEntityLoadTask(BaseEntity* parent, Net::Mode mode, bool forceReload)
    : m_entity(parent), m_mode(mode), m_forceReload(forceReload && mode == Net::Mode::Online)
{}

void BaseEntityLoadTask::executeTask()
{
    const QString fname = QDir("meta").absoluteFilePath(m_entity->localFilename());
    auto hashMatches = false;
    // the file exists on disk try to load it
    if (QFile::exists(fname)) {
        auto loadCached = [this, &fname]() -> Result<> {
            QByteArray fileData;
            if (m_entity->m_load_status == BaseEntity::LoadStatus::NotLoaded || m_entity->m_file_sha256.isEmpty()) {
                setStatus(tr("Loading local file"));
                TRY_INTO(fileData, readMetadataFile(fname))
                m_entity->m_file_sha256 = Hashing::hash(fileData, Hashing::Algorithm::Sha256);
            }

            const auto& expected = m_entity->m_sha256;
            const auto& actual = m_entity->m_file_sha256;
            if (m_mode == Net::Mode::Online && !expected.isEmpty() && expected != actual)
                return std::unexpected(QStringLiteral("Checksum mismatch, expected sha256: %1, got: %2").arg(expected, actual));

            if (m_entity->m_load_status == BaseEntity::LoadStatus::NotLoaded) {
                TRY(m_entity->parseBytes(fileData, fname))
                m_entity->m_load_status = BaseEntity::LoadStatus::Local;
            }
            return {};
        };
        if (auto result = loadCached(); !result) {
            qWarning() << "Failed to load metadata cache" << fname << result.error();
            FS::deletePath(fname);
            m_entity->m_file_sha256.clear();
            m_entity->m_load_status = BaseEntity::LoadStatus::NotLoaded;
        } else {
            hashMatches = m_entity->m_sha256 == m_entity->m_file_sha256;
        }
    }
    // if we need remote update, run the update task
    auto wasLoadedOffline = m_entity->m_load_status != BaseEntity::LoadStatus::NotLoaded && m_mode == Net::Mode::Offline;
    // A matching hash only counts after the cached body has parsed successfully.
    auto wasLoadedRemote = m_entity->m_sha256.isEmpty() ? m_entity->m_load_status == BaseEntity::LoadStatus::Remote : hashMatches;
    if (wasLoadedOffline || (wasLoadedRemote && !m_forceReload)) {
        emitSucceeded();
        return;
    }
    m_task.reset(new NetJob(QObject::tr("Download of meta file %1").arg(m_entity->localFilename()), APPLICATION->network()));
    auto url = m_entity->url();
    auto entry = APPLICATION->metacache()->resolveEntry("meta", m_entity->localFilename());
    if (m_forceReload) {
        // A manual refresh needs the body even when the previous validators still match.
        entry->setETag({});
        entry->setRemoteChangedTimestamp({});
    }
    entry->setStale(true);
    // Metadata needs request-level URLs, HTTP cache headers and validators even
    // when the file downloader is configured to batch through a native backend.
    auto dl = Net::ApiRequest::makeCached(url, entry, Net::Request::Option::RequireResponseHeaders);
    dl->setProgress(0, -1);
    dl->setProperty("progressSource", QVariantMap{ { "kind", "metadata" }, { "fileName", m_entity->localFilename() },
                                                  { "url", m_entity->sourceUrl().toString() } });
    // The cache service has a shorter upstream timeout than the launcher.
    // A cache miss or gateway failure must still allow the original download,
    // using the same checksum and parsing validators below.
    if (LocalYggdrasil::instance().isCacheUrl(url))
        dl->setFallbackUrl(m_entity->sourceUrl());
    /*
     * The validator parses the file and loads it into the object.
     * If that fails, the file is not written to storage.
     */
    if (!m_entity->m_sha256.isEmpty())
        dl->addValidator(new Net::ChecksumValidator(QCryptographicHash::Algorithm::Sha256, m_entity->m_sha256));
    dl->addValidator(new ParsingValidator(m_entity));
    m_task->addNetAction(dl);
    m_task->setAskRetry(false);
    connect(m_task.get(), &Task::failed, this, &BaseEntityLoadTask::emitFailed);
    connect(m_task.get(), &Task::aborted, this, &BaseEntityLoadTask::emitAborted);
    connect(m_task.get(), &Task::succeeded, this, [this]() {
        m_entity->m_load_status = BaseEntity::LoadStatus::Remote;
        m_entity->m_file_sha256 = m_entity->m_sha256;
        emitSucceeded();
    });

    connect(m_task.get(), &Task::progress, this, &Task::setProgress);
    connect(m_task.get(), &Task::stepProgress, this, &BaseEntityLoadTask::propagateStepProgress);
    connect(m_task.get(), &Task::status, this, &Task::setStatus);
    connect(m_task.get(), &Task::details, this, &Task::setDetails);

    m_task->start();
}

bool BaseEntityLoadTask::canAbort() const
{
    return m_task ? m_task->canAbort() : false;
}

bool BaseEntityLoadTask::abort()
{
    auto task = m_task;
    return isRunning() && task && task->canAbort() && task->abort();
}

}  // namespace Meta
