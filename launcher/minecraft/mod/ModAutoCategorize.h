// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "Application.h"
#include "FileOperationPool.h"
#include "settings/SettingsObject.h"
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
    {
        setObjectName(m_preferChinese ? QStringLiteral("自动分类模组") : QStringLiteral("Auto-categorize mods"));
    }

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

        hashFiles(m_needHash, Hashing::Algorithm::Sha1);
    }

   private:
    using Request = std::pair<Task::Ptr, QByteArray*>;
    using Reader = void (AutoCategorizeTask::*)(const QByteArray&);
    using Next = void (AutoCategorizeTask::*)();
    static constexpr int kBatchSize = 100;

    void hashFiles(const QList<Item>& files, Hashing::Algorithm algorithm)
    {
        const bool sha = algorithm == Hashing::Algorithm::Sha1;
        if (files.isEmpty()) {
            startProjects();
            return;
        }
        setStatus(sha ? (m_preferChinese ? QStringLiteral("正在计算模组 SHA-1…") : QStringLiteral("Hashing mods for Modrinth…"))
                      : (m_preferChinese ? QStringLiteral("正在计算未匹配模组的指纹…") : QStringLiteral("Fingerprinting unmatched mods…")));
        setProgress(0, files.size());
        auto* watcher = new QFutureWatcher<QString>(this);
        connect(watcher, &QFutureWatcher<QString>::progressValueChanged, this, [this, count = files.size()](int done) {
            setProgress(done, count);
        });
        connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, files, sha] {
            watcher->deleteLater();
            const auto hashes = watcher->future().results();
            for (qsizetype i = 0; i < hashes.size(); ++i) {
                if (sha && !hashes[i].isEmpty())
                    m_sha1ToFiles[hashes[i]].append(files[i].fileName);
                else if (!sha && hashes[i].toUInt())
                    m_murmurToFiles[hashes[i].toUInt()].append(files[i].fileName);
            }
            if (sha) {
                setStatus(m_preferChinese ? QStringLiteral("正在通过 Modrinth 识别模组…") : QStringLiteral("Identifying mods on Modrinth…"));
                enqueue(m_sha1ToFiles.keys(), [this](const QStringList& batch) {
                    return m_modrinthApi.currentVersions(batch, QStringLiteral("sha1"));
                }, &AutoCategorizeTask::readModrinthHash);
                runBatches(&AutoCategorizeTask::hashUnmatched);
            } else {
                setStatus(m_preferChinese ? QStringLiteral("正在通过 CurseForge 识别模组…") : QStringLiteral("Identifying mods on CurseForge…"));
                enqueue(m_murmurToFiles.keys(), [this](const QList<uint>& batch) {
                    return m_flameApi.matchFingerprints(batch);
                }, &AutoCategorizeTask::readFlameFingerprint);
                runBatches(&AutoCategorizeTask::startProjects);
            }
        });
        watcher->setFuture(QtConcurrent::mapped(&fileOperationPool(), files, [algorithm](const Item& item) {
            return item.filePath.isEmpty() ? QString() : Hashing::hash(item.filePath, algorithm);
        }));
    }

    void hashUnmatched()
    {
        QList<Item> remaining;
        for (const auto& item : m_needHash) {
            if (!m_matchedFiles.contains(item.fileName)) remaining.append(item);
        }
        hashFiles(remaining, Hashing::Algorithm::Murmur2);
    }

    void startProjects()
    {
        setStatus(m_preferChinese ? QStringLiteral("正在获取模组分类…") : QStringLiteral("Fetching mod categories…"));
        enqueue(m_modrinthProjects.keys(), [this](const QStringList& ids) { return m_modrinthApi.getProjects(ids); },
                &AutoCategorizeTask::readModrinthProject);
        enqueue(m_flameProjects.keys(), [this](const QStringList& ids) { return m_flameApi.getProjects(ids); },
                &AutoCategorizeTask::readFlameProject);
        runBatches(&AutoCategorizeTask::finishCategorization);
    }

    template<typename T, typename MakeRequest>
    void enqueue(const QList<T>& keys, MakeRequest makeRequest, Reader read)
    {
        for (qsizetype i = 0; i < keys.size(); i += kBatchSize) {
            m_batches.append([makeRequest, batch = keys.mid(i, kBatchSize), read] {
                return std::make_pair(makeRequest(batch), read);
            });
        }
    }

    void runBatches(Next next)
    {
        m_total = m_batches.size();
        pump(next);
    }

    // Only the GUI thread merges responses. Finish each lookup stage before
    // issuing fallback requests, so network timing never changes provider priority.
    void pump(Next next)
    {
        const int limit = qBound(1, APPLICATION->settings()->get("NumberOfConcurrentDownloads").toInt(), 4);
        while (m_active.size() < limit && !m_batches.isEmpty()) {
            auto [request, read] = m_batches.takeFirst()();
            auto task = request.first;
            // ByteArraySink owns the response. Keep its NetJob alive through parsing.
            auto* response = request.second;
            if (!task || !response) continue;
            auto* ptr = task.get();
            m_active.insert(ptr, task);
            connect(ptr, &Task::aborted, this, [this] { if (isRunning()) emitAborted(); });
            connect(ptr, &Task::finished, this, [this, ptr, read, response, next] {
                if (!isRunning()) return;
                const auto completed = m_active.take(ptr);
                if (completed->wasSuccessful()) (this->*read)(*response);
                pump(next);
            }, Qt::QueuedConnection);
            task->start();
            if (!isRunning()) return;
        }
        setProgress(m_total - m_batches.size() - m_active.size(), m_total);
        if (m_active.isEmpty()) (this->*next)();
    }

    void readModrinthHash(const QByteArray& response)
    {
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(response, &err);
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
    }

    void readFlameFingerprint(const QByteArray& response)
    {
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(response, &err);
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
    }

    void readModrinthProject(const QByteArray& response)
    {
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(response, &err);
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
    }

    void readFlameProject(const QByteArray& response)
    {
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(response, &err);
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

    QList<std::function<std::pair<Request, Reader>()>> m_batches;
    QHash<Task*, Task::Ptr> m_active;
    qsizetype m_total = 0;

    ModrinthAPI m_modrinthApi;
    FlameAPI m_flameApi;
};

}  // namespace ModAutoCategorize
