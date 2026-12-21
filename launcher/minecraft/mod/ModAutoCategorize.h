// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "minecraft/mod/Mod.h"
#include "minecraft/mod/ModCategoryStore.h"
#include "modplatform/ModIndex.h"
#include "modplatform/flame/FlameAPI.h"
#include "modplatform/helpers/HashUtils.h"
#include "modplatform/modrinth/ModrinthAPI.h"
#include "tasks/Task.h"

#include <QDir>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtConcurrent>

#include <functional>
#include <memory>

namespace ModAutoCategorize {

struct Item {
    QString fileName;
    QString filePath;
    bool hasMetadata = false;
    ModPlatform::ResourceProvider provider = ModPlatform::ResourceProvider::MODRINTH;
    QString projectId;

    static Item fromMod(const Mod& mod)
    {
        Item item;
        item.fileName = ModCategoryStore::normalizeKey(mod.fileinfo().fileName());
        item.filePath = mod.fileinfo().absoluteFilePath();
        if (auto meta = mod.metadata(); meta && meta->project_id.isValid()) {
            const QString id = meta->project_id.toString().trimmed();
            if (!id.isEmpty()) {
                item.hasMetadata = true;
                item.provider = meta->provider;
                item.projectId = id;
            }
        }
        return item;
    }
};

struct Result {
    int totalConsidered = 0;
    int categorized = 0;
    int skippedExisting = 0;
    int unresolved = 0;
    QHash<QString, QString> assigned;
    QStringList categories;
};

inline bool isLoaderOrGenericTag(const QString& tag)
{
    static const QSet<QString> ignored = {
        QStringLiteral("fabric"),     QStringLiteral("forge"),       QStringLiteral("neoforge"),
        QStringLiteral("quilt"),      QStringLiteral("liteloader"),  QStringLiteral("rift"),
        QStringLiteral("babric"),     QStringLiteral("bta-babric"),  QStringLiteral("legacy-fabric"),
        QStringLiteral("ornithe"),    QStringLiteral("datapack"),    QStringLiteral("minecraft"),
        QStringLiteral("bukkit"),     QStringLiteral("spigot"),      QStringLiteral("paper"),
        QStringLiteral("purpur"),     QStringLiteral("folia"),       QStringLiteral("bungeecord"),
        QStringLiteral("velocity"),   QStringLiteral("waterfall"),   QStringLiteral("sponge"),
        QStringLiteral("modloader"),  QStringLiteral("cleanroom"),
    };
    return ignored.contains(tag);
}

inline QString normalizeTag(const QString& raw)
{
    QString s = raw.trimmed().toLower();
    s.replace(QLatin1Char('_'), QLatin1Char('-'));
    s.replace(QLatin1Char(' '), QLatin1Char('-'));
    return s;
}

/// Maps raw Modrinth / CurseForge category slugs or names to a concise localized category.
inline QString mapRawCategory(const QStringList& rawCategories, bool preferChinese)
{
    QStringList normalized;
    normalized.reserve(rawCategories.size());
    for (const auto& raw : rawCategories) {
        const QString n = normalizeTag(raw);
        if (!n.isEmpty() && !isLoaderOrGenericTag(n))
            normalized.append(n);
    }
    if (normalized.isEmpty())
        return {};

    struct Rule {
        const char* zh;
        const char* en;
        std::initializer_list<const char*> keywords;
    };

    static const Rule rules[] = {
        { "前置库", "Library", { "library", "library-api", "api", "core", "framework" } },
        { "性能优化", "Optimization", { "optimization", "performance", "fps" } },
        { "科技", "Technology",
          { "technology", "tech", "automation", "redstone", "energy", "processing", "pipes", "transport",
            "applied-energistics-2", "thermal-expansion", "industrial", "create", "mekanism", "genetics" } },
        { "魔法", "Magic", { "magic", "blood-magic", "thaumcraft", "botania", "alchemy", "enchanting" } },
        { "冒险与战斗", "Adventure & Combat",
          { "adventure", "adventure-rpg", "rpg", "dungeons", "exploration", "mobs", "combat", "equipment",
            "armor-weapons-tools", "weapons", "armor", "bosses", "quests" } },
        { "世界生成", "Worldgen",
          { "worldgen", "world-gen", "biomes", "structures", "dimensions", "ores-resources", "world-biomes",
            "world-dimensions", "world-ores-resources", "world-structures", "world-mobs" } },
        { "农业与食物", "Food & Farming", { "food", "farming", "crops", "agriculture", "cooking" } },
        { "建筑与装饰", "Decoration", { "decoration", "cosmetic", "building", "furniture", "aesthetics", "blocks" } },
        { "存储", "Storage", { "storage", "backpacks", "chests", "inventory" } },
        { "多人与服务器", "Multiplayer", { "economy", "social", "multiplayer", "server-utility", "chat", "security" } },
        { "实用工具", "Utility",
          { "utility", "management", "qol", "utility-qol", "map-information", "hud", "gui", "minigame", "tweaks",
            "misc", "cursed", "challenging", "game-mechanics", "recipe", "information", "addons", "twitch" } },
    };

    for (const auto& rule : rules) {
        for (const auto& tag : normalized) {
            for (const char* kw : rule.keywords) {
                const QLatin1StringView key(kw);
                if (tag == key || tag.contains(key))
                    return preferChinese ? QString::fromUtf8(rule.zh) : QString::fromUtf8(rule.en);
            }
        }
    }

    // Fallback to the first non-loader category with clean capitalization
    QString fallback = rawCategories.first().trimmed();
    for (const auto& raw : rawCategories) {
        const QString n = normalizeTag(raw);
        if (!n.isEmpty() && !isLoaderOrGenericTag(n)) {
            fallback = raw.trimmed();
            break;
        }
    }
    if (fallback.isEmpty())
        return {};
    fallback.replace(QLatin1Char('-'), QLatin1Char(' '));
    fallback[0] = fallback[0].toUpper();
    return fallback;
}

class AutoCategorizeTask final : public Task {
   public:
    AutoCategorizeTask(QDir modsDir, QList<Item> items, bool overwriteExisting, bool preferChinese, std::shared_ptr<Result> result)
        : m_modsDir(std::move(modsDir)),
          m_items(std::move(items)),
          m_overwriteExisting(overwriteExisting),
          m_preferChinese(preferChinese),
          m_result(result ? std::move(result) : std::make_shared<Result>())
    {}

    std::shared_ptr<Result> result() const { return m_result; }

   protected:
    void executeTask() override
    {
        setStatus(m_preferChinese ? QStringLiteral("正在读取模组分类信息…") : QStringLiteral("Reading mod categories…"));
        m_store.load(m_modsDir);

        for (const auto& item : m_items) {
            if (item.fileName.isEmpty())
                continue;
            if (!m_overwriteExisting && !m_store.categoryFor(item.fileName).isEmpty()) {
                m_result->skippedExisting++;
                continue;
            }
            m_pending.append(item);
        }
        m_result->totalConsidered = m_pending.size();

        if (m_pending.isEmpty()) {
            m_result->categories = m_store.categories();
            emitSucceeded();
            return;
        }

        for (const auto& item : m_pending) {
            if (item.hasMetadata) {
                if (item.provider == ModPlatform::ResourceProvider::MODRINTH)
                    m_modrinthProjects[item.projectId].append(item.fileName);
                else if (item.provider == ModPlatform::ResourceProvider::FLAME)
                    m_flameProjects[item.projectId].append(item.fileName);
                else
                    m_needHash.append(item);
            } else {
                m_needHash.append(item);
            }
        }

        if (m_needHash.isEmpty()) {
            startModrinthProjects();
            return;
        }

        setStatus(m_preferChinese ? QStringLiteral("正在计算未索引模组的校验值…") : QStringLiteral("Hashing unindexed mods…"));
        auto itemsToHash = m_needHash;
        auto* watcher = new QFutureWatcher<QList<HashedItem>>(this);
        connect(watcher, &QFutureWatcher<QList<HashedItem>>::finished, this, [this, watcher] {
            const auto hashed = watcher->result();
            watcher->deleteLater();
            for (const auto& h : hashed) {
                if (!h.sha1.isEmpty())
                    m_sha1ToFiles[h.sha1].append(h.fileName);
                if (h.murmur2 != 0)
                    m_murmurToFiles[h.murmur2].append(h.fileName);
            }
            startModrinthHashes();
        });
        watcher->setFuture(QtConcurrent::run([itemsToHash] {
            QList<HashedItem> out;
            out.reserve(itemsToHash.size());
            for (const auto& item : itemsToHash) {
                HashedItem h;
                h.fileName = item.fileName;
                if (!item.filePath.isEmpty() && QFileInfo::exists(item.filePath)) {
                    h.sha1 = Hashing::hash(item.filePath, Hashing::Algorithm::Sha1);
                    const QString m = Hashing::hash(item.filePath, Hashing::Algorithm::Murmur2);
                    h.murmur2 = m.toUInt();
                }
                out.append(std::move(h));
            }
            return out;
        }));
    }

   private:
    struct HashedItem {
        QString fileName;
        QString sha1;
        uint murmur2 = 0;
    };

    static constexpr int kBatchSize = 100;

    void startModrinthHashes()
    {
        m_sha1Batches = chunkList(m_sha1ToFiles.keys(), kBatchSize);
        runNextModrinthHashBatch(0);
    }

    void runNextModrinthHashBatch(int index)
    {
        if (index >= m_sha1Batches.size()) {
            startFlameFingerprints();
            return;
        }
        setStatus(m_preferChinese ? QStringLiteral("正在通过 Modrinth 识别模组…")
                                  : QStringLiteral("Identifying mods on Modrinth…"));
        auto [task, response] = m_modrinthApi.currentVersions(m_sha1Batches[index], QStringLiteral("sha1"));
        if (!task) {
            runNextModrinthHashBatch(index + 1);
            return;
        }
        m_currentSubtask = task;
        connect(task.get(), &Task::succeeded, this, [this, response, index] {
            QJsonParseError err{};
            const auto doc = QJsonDocument::fromJson(*response, &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                const auto obj = doc.object();
                for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                    const QString projectId = it.value().toObject().value(QStringLiteral("project_id")).toString().trimmed();
                    if (projectId.isEmpty())
                        continue;
                    for (const auto& fileName : m_sha1ToFiles.value(it.key())) {
                        m_modrinthProjects[projectId].append(fileName);
                        m_matchedFiles.insert(fileName);
                    }
                }
            }
            delete response;
            runNextModrinthHashBatch(index + 1);
        });
        connect(task.get(), &Task::failed, this, [this, response, index](const QString&) {
            delete response;
            runNextModrinthHashBatch(index + 1);
        });
        connect(task.get(), &Task::aborted, this, [this, response] {
            delete response;
            emitAborted();
        });
        task->start();
    }

    void startFlameFingerprints()
    {
        QList<uint> remainingFingerprints;
        for (auto it = m_murmurToFiles.constBegin(); it != m_murmurToFiles.constEnd(); ++it) {
            bool anyUnmatched = false;
            for (const auto& fileName : it.value()) {
                if (!m_matchedFiles.contains(fileName)) {
                    anyUnmatched = true;
                    break;
                }
            }
            if (anyUnmatched)
                remainingFingerprints.append(it.key());
        }
        m_fingerprintBatches = chunkList(remainingFingerprints, kBatchSize);
        runNextFlameFingerprintBatch(0);
    }

    void runNextFlameFingerprintBatch(int index)
    {
        if (index >= m_fingerprintBatches.size()) {
            startModrinthProjects();
            return;
        }
        setStatus(m_preferChinese ? QStringLiteral("正在通过 CurseForge 识别模组…")
                                  : QStringLiteral("Identifying mods on CurseForge…"));
        auto [task, response] = m_flameApi.matchFingerprints(m_fingerprintBatches[index]);
        if (!task) {
            runNextFlameFingerprintBatch(index + 1);
            return;
        }
        m_currentSubtask = task;
        connect(task.get(), &Task::succeeded, this, [this, response, index] {
            QJsonParseError err{};
            const auto doc = QJsonDocument::fromJson(*response, &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                const auto exactMatches =
                    doc.object().value(QStringLiteral("data")).toObject().value(QStringLiteral("exactMatches")).toArray();
                for (const auto& entryVal : exactMatches) {
                    const auto entry = entryVal.toObject();
                    const auto fileObj = entry.value(QStringLiteral("file")).toObject();
                    const qint64 modId = entry.value(QStringLiteral("id")).toInteger(fileObj.value(QStringLiteral("modId")).toInteger(0));
                    const uint fp = static_cast<uint>(fileObj.value(QStringLiteral("fileFingerprint")).toInteger(0));
                    if (modId <= 0 || fp == 0)
                        continue;
                    const QString modIdStr = QString::number(modId);
                    for (const auto& fileName : m_murmurToFiles.value(fp)) {
                        if (!m_matchedFiles.contains(fileName)) {
                            m_flameProjects[modIdStr].append(fileName);
                            m_matchedFiles.insert(fileName);
                        }
                    }
                }
            }
            delete response;
            runNextFlameFingerprintBatch(index + 1);
        });
        connect(task.get(), &Task::failed, this, [this, response, index](const QString&) {
            delete response;
            runNextFlameFingerprintBatch(index + 1);
        });
        connect(task.get(), &Task::aborted, this, [this, response] {
            delete response;
            emitAborted();
        });
        task->start();
    }

    void startModrinthProjects()
    {
        m_modrinthIdBatches = chunkList(m_modrinthProjects.keys(), kBatchSize);
        runNextModrinthProjectBatch(0);
    }

    void runNextModrinthProjectBatch(int index)
    {
        if (index >= m_modrinthIdBatches.size()) {
            startFlameProjects();
            return;
        }
        setStatus(m_preferChinese ? QStringLiteral("正在获取 Modrinth 模组分类…")
                                  : QStringLiteral("Fetching Modrinth mod categories…"));
        auto [task, response] = m_modrinthApi.getProjects(m_modrinthIdBatches[index]);
        if (!task) {
            runNextModrinthProjectBatch(index + 1);
            return;
        }
        m_currentSubtask = task;
        connect(task.get(), &Task::succeeded, this, [this, response, index] {
            QJsonParseError err{};
            const auto doc = QJsonDocument::fromJson(*response, &err);
            if (err.error == QJsonParseError::NoError && doc.isArray()) {
                for (const auto& projVal : doc.array()) {
                    const auto proj = projVal.toObject();
                    const QString id = proj.value(QStringLiteral("id")).toString().trimmed();
                    if (id.isEmpty())
                        continue;
                    QStringList cats;
                    for (const auto& c : proj.value(QStringLiteral("categories")).toArray())
                        cats.append(c.toString());
                    for (const auto& c : proj.value(QStringLiteral("additional_categories")).toArray())
                        cats.append(c.toString());
                    const QString mapped = mapRawCategory(cats, m_preferChinese);
                    if (!mapped.isEmpty()) {
                        for (const auto& fileName : m_modrinthProjects.value(id))
                            m_resolvedCategories.insert(fileName, mapped);
                    }
                }
            }
            delete response;
            runNextModrinthProjectBatch(index + 1);
        });
        connect(task.get(), &Task::failed, this, [this, response, index](const QString&) {
            delete response;
            runNextModrinthProjectBatch(index + 1);
        });
        connect(task.get(), &Task::aborted, this, [this, response] {
            delete response;
            emitAborted();
        });
        task->start();
    }

    void startFlameProjects()
    {
        m_flameIdBatches = chunkList(m_flameProjects.keys(), kBatchSize);
        runNextFlameProjectBatch(0);
    }

    void runNextFlameProjectBatch(int index)
    {
        if (index >= m_flameIdBatches.size()) {
            finishCategorization();
            return;
        }
        setStatus(m_preferChinese ? QStringLiteral("正在获取 CurseForge 模组分类…")
                                  : QStringLiteral("Fetching CurseForge mod categories…"));
        auto [task, response] = m_flameApi.getProjects(m_flameIdBatches[index]);
        if (!task) {
            runNextFlameProjectBatch(index + 1);
            return;
        }
        m_currentSubtask = task;
        connect(task.get(), &Task::succeeded, this, [this, response, index] {
            QJsonParseError err{};
            const auto doc = QJsonDocument::fromJson(*response, &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                const auto data = doc.object().value(QStringLiteral("data")).toArray();
                for (const auto& projVal : data) {
                    const auto proj = projVal.toObject();
                    const qint64 id = proj.value(QStringLiteral("id")).toInteger(0);
                    if (id <= 0)
                        continue;
                    const qint64 primaryId = proj.value(QStringLiteral("primaryCategoryId")).toInteger(0);
                    QStringList primaryCats;
                    QStringList otherCats;
                    for (const auto& catVal : proj.value(QStringLiteral("categories")).toArray()) {
                        const auto catObj = catVal.toObject();
                        const QString slug = catObj.value(QStringLiteral("slug")).toString().trimmed();
                        const QString name = catObj.value(QStringLiteral("name")).toString().trimmed();
                        const QString token = !slug.isEmpty() ? slug : name;
                        if (token.isEmpty())
                            continue;
                        if (primaryId > 0 && catObj.value(QStringLiteral("id")).toInteger(0) == primaryId)
                            primaryCats.append(token);
                        else
                            otherCats.append(token);
                    }
                    QStringList ordered = primaryCats;
                    ordered.append(otherCats);
                    const QString mapped = mapRawCategory(ordered, m_preferChinese);
                    if (!mapped.isEmpty()) {
                        const QString idStr = QString::number(id);
                        for (const auto& fileName : m_flameProjects.value(idStr)) {
                            if (!m_resolvedCategories.contains(fileName))
                                m_resolvedCategories.insert(fileName, mapped);
                        }
                    }
                }
            }
            delete response;
            runNextFlameProjectBatch(index + 1);
        });
        connect(task.get(), &Task::failed, this, [this, response, index](const QString&) {
            delete response;
            runNextFlameProjectBatch(index + 1);
        });
        connect(task.get(), &Task::aborted, this, [this, response] {
            delete response;
            emitAborted();
        });
        task->start();
    }

    void finishCategorization()
    {
        for (const auto& item : m_pending) {
            const QString cat = m_resolvedCategories.value(item.fileName);
            if (!cat.isEmpty()) {
                m_store.setCategory({ item.fileName }, cat);
                m_result->assigned.insert(item.fileName, cat);
                m_result->categorized++;
            } else {
                m_result->unresolved++;
            }
        }
        if (m_result->categorized > 0)
            m_store.save(m_modsDir);
        m_result->categories = m_store.categories();
        emitSucceeded();
    }

    template <typename T>
    static QList<QList<T>> chunkList(const QList<T>& list, int size)
    {
        QList<QList<T>> chunks;
        for (int i = 0; i < list.size(); i += size)
            chunks.append(list.mid(i, size));
        return chunks;
    }

    QDir m_modsDir;
    QList<Item> m_items;
    bool m_overwriteExisting = false;
    bool m_preferChinese = false;
    std::shared_ptr<Result> m_result;

    ModCategoryStore m_store;
    QList<Item> m_pending;
    QList<Item> m_needHash;
    QHash<QString, QStringList> m_sha1ToFiles;
    QHash<uint, QStringList> m_murmurToFiles;
    QSet<QString> m_matchedFiles;
    QHash<QString, QStringList> m_modrinthProjects;
    QHash<QString, QStringList> m_flameProjects;
    QHash<QString, QString> m_resolvedCategories;

    QList<QStringList> m_sha1Batches;
    QList<QList<uint>> m_fingerprintBatches;
    QList<QStringList> m_modrinthIdBatches;
    QList<QStringList> m_flameIdBatches;

    ModrinthAPI m_modrinthApi;
    FlameAPI m_flameApi;
    Task::Ptr m_currentSubtask;
};

}  // namespace ModAutoCategorize
