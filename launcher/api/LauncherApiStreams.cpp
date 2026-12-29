// SPDX-License-Identifier: MPL-2.0
#include "LauncherApiStreams.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QSet>
#include <QUuid>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <utility>

#include "Application.h"
#include "HardwareInfo.h"
#include "api/AsyncTaskRuntime.h"
#include "api/InstanceCollaboration.h"
#include "api/LauncherApiObjects.h"
#include "VanillaInstance.h"
#include "InstanceList.h"
#include "api/LauncherApiSupport.h"
#include "api/LauncherApiDomains.h"
#include "minecraft/auth/AccountList.h"
#include "api/ApiTypes.h"
#include "launch/LaunchTask.h"
#include "minecraft/online/YukariConnect.h"
#include "server/ServerLaunchTask.h"
#include "ui/themes/AppearanceService.h"
#include "ui/themes/ThemeManager.h"

using LauncherApiModel::InstanceObject;

struct LauncherApiStreams::Subscription {
    QString id, type, instance, instanceReference;
    QPointer<BaseInstance> model;
    bool removed = false;

    bool current() const
    {
        return !removed && model && InstanceObject::referenceFor(model.data()) == instanceReference &&
               APPLICATION->instances()->getInstanceByIdOrUuid(instanceReference) == model.data();
    }
    struct Event { QJsonObject json; qsizetype bytes; };
    QList<Event> events;
    qint64 sequence = 0, notifyCursor = 0;
    qsizetype bytes = 0;
    QObject context;
    std::unique_ptr<QObject> taskContext;
    std::shared_ptr<QObject> instanceFiles;
};

namespace {
using namespace ApiSupport;
QString pathKey(QString path)
{
    path = QDir::fromNativeSeparators(path);
#ifdef Q_OS_WIN
    return path.toLower();
#else
    return path;
#endif
}
bool isInsidePath(const QString& root, const QString& candidate)
{
    const auto rootKey = pathKey(root);
    const auto candidateKey = pathKey(candidate);
    return candidateKey == rootKey || candidateKey.startsWith(rootKey + '/');
}
QString boundedLogPath(BaseInstance* instance, const QString& requested)
{
    auto roots = instance->getLogFileSearchPaths();
    roots.append(QDir(instance->gameRoot()).filePath("logs"));
    for (const auto& root : roots) {
        const auto rootPath = QFileInfo(root).canonicalFilePath();
        if (rootPath.isEmpty()) continue;
        const QFileInfo candidate(QDir::isAbsolutePath(requested) ? requested : QDir(root).filePath(requested));
        if (candidate.isFile() && isInsidePath(rootPath, candidate.canonicalFilePath()) &&
            pathKey(candidate.canonicalFilePath()) != pathKey(rootPath)) return candidate.absoluteFilePath();
    }
    return {};
}
// One set of native watches for all sessions. Never instantiate resource models
// or walk the game tree: only inspect known roots and direct patch JSON files.
class InstanceFileChanges final : public QObject {
    enum Field { Anchor = 0, Resources = 1, Components = 2 };
    using Paths = QHash<QString, int>;
    QFileSystemWatcher watcher;
    QTimer timer;
    QHash<QString, QPointer<BaseInstance>> models;
    QHash<QString, Paths> pathsById;
    QHash<QString, QSet<QString>> idsByPath;
    QHash<QString, int> pending;
    QSet<QString> refresh, rearm;
    bool listDirty = false;
    int warmRow = -1;
    bool catchUp = false;

    void completeWarmup()
    {
        warmRow = -1;
        // A resource or component could have changed before its watch was armed.
        // A single invalidation covers the gap without replaying every directory.
        if (std::exchange(catchUp, false))
            InstanceCollaboration::instance().notify({}, { "resources", "components" });
    }
    using ComponentStamp = QHash<QString, QPair<QDateTime, qint64>>;
    QHash<QString, ComponentStamp> published;

    static ComponentStamp stamp(const Paths& paths)
    {
        ComponentStamp result;
        for (auto it = paths.cbegin(); it != paths.cend(); ++it) {
            if (!(it.value() & Components)) continue;
            const QFileInfo file(it.key());
            result.insert(it.key(), { file.lastModified(), file.size() });
        }
        return result;
    }

    static Paths pathsFor(BaseInstance* model)
    {
        Paths paths;
        auto add = [&paths](const QString& path, Field field, bool file = false) {
            if (path.isEmpty()) return;
#ifdef Q_OS_WIN
            // Avoid Qt's extra link/junction probes for each ordinary folder.
            // Keep Qt semantics for reparse points, long paths and unusual files.
            if (path.size() < MAX_PATH && QDir::isAbsolutePath(path)) {
                const auto native = QDir::toNativeSeparators(path);
                const auto attrs = GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
                if (attrs == INVALID_FILE_ATTRIBUTES) {
                    const auto error = GetLastError();
                    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return;
                } else if (!(attrs & FILE_ATTRIBUTE_REPARSE_POINT) && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                    if (!file) paths[QFileInfo(path).absoluteFilePath()] |= field;
                    return;
                }
            }
#endif
            const QFileInfo info(path);
            if (!(file ? info.isFile() : info.isDir()) || info.isSymLink() || info.isJunction()) return;
            paths[info.absoluteFilePath()] |= field;
        };
        const QDir root(model->instanceRoot());
        const QDir game(model->gameRoot());
        add(root.absolutePath(), Anchor);
        add(game.absolutePath(), Anchor);
        add(model->modsRoot(), Resources);
        if (auto* client = dynamic_cast<MinecraftInstance*>(model)) {
            for (const auto name : { "coremods", "nilmods", "resourcepacks", "texturepacks", "shaderpacks", "saves",
                                     "custom-models", "schematics", "config/yes_steve_model/custom" })
                add(game.filePath(name), Resources);
            add(game.filePath("config"), Anchor);
            add(game.filePath("config/yes_steve_model"), Anchor);
            const auto packs = QFileInfo(client->dataPacksDir()).absoluteFilePath();
            if (isInsidePath(game.absolutePath(), packs)) add(packs, Resources);
            add(client->jarModsDir(), Resources);
            if (auto* vanilla = dynamic_cast<VanillaInstance*>(client)) {
                // componentRoot() materializes a temporary profile; observe the original instead.
                const auto json = vanilla->descriptor().layout.versionJson;
                add(QFileInfo(json).absolutePath(), Anchor);
                add(json, Components, true);
            } else {
                add(root.filePath("mmc-pack.json"), Components, true);
                const QDir patches(root.filePath("patches"));
                add(patches.absolutePath(), Components);
                if (paths.contains(patches.absolutePath())) {
                    for (const auto& file : patches.entryList({ "*.json" }, QDir::Files | QDir::NoSymLinks, QDir::NoSort))
                        add(patches.filePath(file), Components, true);
                }
            }
        } else {
            add(game.filePath("plugins"), Resources);
        }
        return paths;
    }

    int updatePaths(const QString& id, const Paths& next, QStringList* additions = nullptr)
    {
        int changes = Anchor;
        const auto previous = pathsById.take(id);
        for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
            if (next.contains(it.key())) continue;
            changes |= it.value();
            auto owners = idsByPath.find(it.key());
            if (owners != idsByPath.end() && owners->remove(id) && owners->isEmpty()) {
                idsByPath.erase(owners);
                watcher.removePath(it.key());
            }
        }
        for (auto it = next.cbegin(); it != next.cend(); ++it) {
            if (previous.contains(it.key())) continue;
            changes |= it.value();
            auto& owners = idsByPath[it.key()];
            if (owners.isEmpty()) {
                if (additions) additions->append(it.key());
                else watcher.addPath(it.key());
            }
            owners.insert(id);
        }
        if (!next.isEmpty()) pathsById.insert(id, next);
        return changes;
    }

    // Use the idle interval while WebView2 starts. Yield between small
    // batches so an early command does not wait for every directory scan.
    void warmBatch()
    {
        auto* list = APPLICATION_DYN ? APPLICATION->instances() : nullptr;
        if (!list || warmRow < 0) return;
        QElapsedTimer budget;
        budget.start();
        QStringList additions;
        while (warmRow < list->count()) {
            auto* model = list->at(warmRow++);
            const auto id = InstanceObject::referenceFor(model);
            if (models.value(id) == model) continue;
            models.insert(id, model);
            updatePaths(id, pathsFor(model), &additions);
            if (budget.elapsed() >= 8) break;
        }
        if (!additions.isEmpty()) watcher.addPaths(additions);
        if (warmRow < list->count()) QTimer::singleShot(1, this, &InstanceFileChanges::warmBatch);
        else completeWarmup();
    }

    void reconcile()
    {
        warmRow = -1;
        auto* list = APPLICATION_DYN ? APPLICATION->instances() : nullptr;
        if (!list) return;
        QHash<QString, QPointer<BaseInstance>> next;
        QStringList additions;
        for (int i = 0; i < list->count(); ++i) {
            auto* model = list->at(i);
            const auto id = InstanceObject::referenceFor(model);
            next.insert(id, model);
            if (models.value(id) != model) {
                pending.remove(id);
                refresh.remove(id);
                published.remove(id);
                updatePaths(id, pathsFor(model), &additions);
            }
        }
        for (const auto& id : models.keys()) {
            if (next.contains(id)) continue;
            updatePaths(id, {});
            pending.remove(id);
            refresh.remove(id);
            published.remove(id);
        }
        if (!additions.isEmpty()) watcher.addPaths(additions);
        models.swap(next);
        completeWarmup();
    }

    void changed(const QString& path)
    {
        const auto owners = idsByPath.value(path);
        for (const auto& id : owners) {
            const int field = pathsById.value(id).value(path);
            pending[id] |= field;
            if (field != Resources || !QFileInfo::exists(path)) refresh.insert(id);
        }
        // A fixed window bounds latency even during continuous downloads.
        if (!timer.isActive()) timer.start();
    }

    void flush()
    {
        if (std::exchange(listDirty, false)) reconcile();
        auto batch = std::exchange(pending, {});
        const auto alreadyPublished = std::exchange(published, {});
        const auto dirty = std::exchange(refresh, {});
        for (const auto& id : dirty) {
            if (auto* model = models.value(id).data()) batch[id] |= updatePaths(id, pathsFor(model));
        }
        // QFileSystemWatcher drops paths on deletion/atomic replacement. The
        // replacement may not have existed yet when fileChanged was delivered.
        for (const auto& path : std::exchange(rearm, QSet<QString>{}))
            if (idsByPath.contains(path)) watcher.addPath(path);
        for (auto it = batch.cbegin(); it != batch.cend(); ++it) {
            if (!models.value(it.key()) || APPLICATION->instances()->getInstanceByIdOrUuid(it.key()) != models.value(it.key()).data()) continue;
            QStringList fields;
            if (it.value() & Resources) fields << "resources";
            if ((it.value() & Components) && (!alreadyPublished.contains(it.key()) ||
                alreadyPublished.value(it.key()) != stamp(pathsById.value(it.key()))))
                fields << "components";
            if (!fields.isEmpty()) InstanceCollaboration::instance().notify(it.key(), fields);
        }
    }

   public:
    explicit InstanceFileChanges(bool warm = false)
    {
        timer.setSingleShot(true);
        timer.setInterval(100);
        connect(&timer, &QTimer::timeout, this, &InstanceFileChanges::flush);
        if (auto* list = APPLICATION_DYN ? APPLICATION->instances() : nullptr) {
            const auto schedule = [this] {
                listDirty = true;
                if (!timer.isActive()) timer.start();
            };
            connect(list, &QAbstractItemModel::rowsInserted, this, schedule);
            connect(list, &QAbstractItemModel::rowsRemoved, this, schedule);
            connect(list, &QAbstractItemModel::modelReset, this, schedule);
            connect(list, &InstanceList::instanceRemovalStarting, this, [this](BaseInstance* instance) {
                const auto id = InstanceObject::referenceFor(instance);
                updatePaths(id, {});
                refresh.remove(id);
                pending.remove(id);
                published.remove(id);
            });
            connect(list, &InstanceList::instanceRemovalFailed, this, [this](BaseInstance* instance) {
                const auto id = InstanceObject::referenceFor(instance);
                if (models.value(id) == instance)
                    updatePaths(id, pathsFor(instance));
            });
        }
        connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString& path) {
            if (!QFileInfo::exists(path)) rearm.insert(path);
            changed(path);
        });
        connect(&watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
            rearm.insert(path);
            changed(path);
        });
        connect(&InstanceCollaboration::instance(), &InstanceCollaboration::changedWithReference, this,
                [this](const QString&, const QString& id, const QStringList& fields, qint64) {
                    if (fields.contains("list")) {
                        listDirty = false;
                        reconcile();
                    }
                    // A completed API write already advanced the editor's version.
                    // Ignore its filesystem echo only if the component set still matches.
                    if (fields.contains("components") && models.value(id)) {
                        published.insert(id, stamp(pathsFor(models.value(id).data())));
                        if (!timer.isActive()) timer.start();
                    }
                    if (fields.contains("setting:GlobalDataPacksPath") || fields.contains("setting:VanillaGameDirectoryMode")) {
                        refresh.insert(id);
                        if (!timer.isActive()) timer.start();
                    }
                });
        if (warm) {
            warmRow = 0;
            warmBatch();
        } else {
            reconcile();
        }
    }

    void prepareSubscription(bool progressive, const QString& preferred)
    {
        if (warmRow < 0) return;
        if (!progressive) {
            reconcile();
            return;
        }
        auto* list = APPLICATION->instances();
        auto* model = preferred.isEmpty() ? nullptr : list->getInstanceByIdOrUuid(preferred);
        if (!model && list->count()) model = list->at(0);
        if (model) {
            const auto id = InstanceObject::referenceFor(model);
            if (models.value(id) != model) {
                models.insert(id, model);
                updatePaths(id, pathsFor(model));
            }
        }
        catchUp = true;
    }
};

std::weak_ptr<InstanceFileChanges> sharedInstanceFiles;

QJsonObject subscriptionJson(const QString& id, const QString& type, const QString& instance, const QString& reference = {})
{
    return { { "subscriptionId", id }, { "type", type }, { "instance", instance }, { "instanceReference", reference } };
}
}  // namespace

std::shared_ptr<LauncherApiStreams::Subscription> LauncherApiStreams::create(const QString& type, BaseInstance* instance)
{
    if (m_subscriptions.size() >= 16) return {};
    auto sub = std::make_shared<Subscription>();
    sub->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    sub->type = type;
    if (instance) {
        sub->model = instance;
        sub->instance = instance->id();
        sub->instanceReference = InstanceObject::referenceFor(instance);
        const auto detach = [this, weak = std::weak_ptr<Subscription>(sub)] {
            const auto sub = weak.lock();
            if (!sub || sub->removed || sub->current()) return;
            sub->taskContext.reset();
            for (auto* timer : sub->context.findChildren<QTimer*>()) timer->stop();
            for (auto* watcher : sub->context.findChildren<QFileSystemWatcher*>()) watcher->deleteLater();
            append(sub, { { "kind", "instance.removed" } });
            sub->removed = true;
        };
        QObject::connect(instance, &QObject::destroyed, &sub->context, detach);
        QObject::connect(APPLICATION->instances(), &InstanceList::instancesChanged, &sub->context, detach);
    }
    m_subscriptions.insert(sub->id, sub);
    return sub;
}

void LauncherApiStreams::append(const std::shared_ptr<Subscription>& sub, QJsonObject event)
{
    if (sub->removed) return;
    event.insert("sequence", ++sub->sequence);
    event.insert("subscriptionId", sub->id);
    if (!event.contains("instance")) event.insert("instance", sub->instance);
    if (!event.contains("instanceReference")) event.insert("instanceReference", sub->instanceReference);
    const auto size = QJsonDocument(event).toJson(QJsonDocument::Compact).size();
    sub->events.append({ event, size });
    sub->bytes += size;
    while (sub->events.size() > 512 || sub->bytes > 1024 * 1024) sub->bytes -= sub->events.takeFirst().bytes;
}

void LauncherApiStreams::attachConsole(const std::shared_ptr<Subscription>& sub, LaunchTask* task)
{
    if (!sub->current()) return;
    sub->taskContext = std::make_unique<QObject>();
    append(sub, { { "kind", "console.reset" }, { "available", task != nullptr } });
    if (!task) return;
    const auto weak = std::weak_ptr<Subscription>(sub);
    if (auto server = dynamic_cast<ServerLaunchTask*>(task)) {
        QObject::connect(server, &ServerLaunchTask::readyRead, sub->taskContext.get(), [this, weak](const QByteArray& data) {
            const auto sub = weak.lock();
            if (!sub) return;
            for (qsizetype offset = 0; offset < data.size(); offset += 32768)
                append(sub, { { "kind", "console.data" }, { "encoding", "base64" },
                              { "data", QString::fromLatin1(data.mid(offset, 32768).toBase64()) } });
        });
    } else {
        const auto model = task->getLogModel();
        const auto emitRows = [this, weak, model = QPointer<LogModel>(model.get())](int first, int last) {
            const auto sub = weak.lock();
            if (!sub || !model) return;
            for (int row = first; row <= last; ++row) {
                const auto index = model->index(row, 0);
                const auto text = index.data().toString();
                append(sub, { { "kind", "console.line" }, { "text", text.left(16384) },
                              { "level", index.data(LogModel::LevelRole).toInt() }, { "truncated", text.size() > 16384 } });
            }
        };
        QObject::connect(model.get(), &QAbstractItemModel::rowsInserted, sub->taskContext.get(),
            [emitRows](const QModelIndex&, int first, int last) { emitRows(first, last); });
        QObject::connect(model.get(), &QAbstractItemModel::modelReset, sub->taskContext.get(), [this, weak] {
            if (const auto sub = weak.lock()) append(sub, { { "kind", "console.reset" }, { "available", true } });
        });
        emitRows(qMax(0, model->rowCount() - 200), model->rowCount() - 1);
    }
    QObject::connect(task, &QObject::destroyed, sub->taskContext.get(), [this, weak] {
        if (const auto sub = weak.lock()) append(sub, { { "kind", "console.reset" }, { "available", false } });
    });
}

QJsonObject LauncherApiStreams::subscribeConsole(const QJsonObject& p)
{
    const auto instance = InstanceObject::resolve(p.value("instance").toString()).get();
    if (!instance) return ApiResult::failure("Instance not found.", 2);
    auto sub = create("console", instance);
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    const auto weak = std::weak_ptr<Subscription>(sub);
    QObject::connect(instance, &BaseInstance::launchTaskChanged, &sub->context, [this, weak](LaunchTask* task) {
        if (const auto sub = weak.lock()) attachConsole(sub, task);
    });
    QObject::connect(instance, &BaseInstance::runningStatusChanged, &sub->context, [this, weak](bool running) {
        if (const auto sub = weak.lock()) append(sub, { { "kind", "instance.state" }, { "running", running } });
    });
    attachConsole(sub, instance->getLaunchTask());
    return ApiResult::success(subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference));
}

void LauncherApiStreams::prepareInstanceChanges(QObject* owner)
{
    if (!sharedInstanceFiles.expired()) return;
    InstanceCollaboration::instance().observe();
    auto files = std::make_shared<InstanceFileChanges>(true);
    sharedInstanceFiles = files;
    // An alternate UI may never subscribe. Bound speculative ownership to
    // this session and let actual subscribers keep the watcher thereafter.
    QTimer::singleShot(8000, owner, [files] {});
}

QJsonObject LauncherApiStreams::subscribeChanges(const QString& sessionId, const QJsonObject& options)
{
    auto sub = create("instance-changes");
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    auto& collaboration = InstanceCollaboration::instance();
    collaboration.observe();
    const bool progressive = options.value("progressive").toBool() &&
                             APPLICATION->instances()->count() >= progressiveHomeThreshold;
    auto files = sharedInstanceFiles.lock();
    if (!files) {
        files = std::make_shared<InstanceFileChanges>(progressive);
        sharedInstanceFiles = files;
    }
    files->prepareSubscription(progressive, options.value("preferred").toString());
    sub->instanceFiles = files;
    QObject::connect(&collaboration, &InstanceCollaboration::changedWithReference, &sub->context,
        [this, weak = std::weak_ptr<Subscription>(sub)](const QString& id, const QString& reference, const QStringList& fields, qint64 revision) {
            if (const auto sub = weak.lock())
                append(sub, { { "kind", "instance.changed" }, { "instance", id }, { "instanceReference", reference },
                              { "fields", QJsonArray::fromStringList(fields) }, { "revision", revision } });
        });
    return ApiResult::success(QJsonObject{ { "subscriptionId", sub->id }, { "revision", collaboration.revision() },
                                           { "sessionId", sessionId } });
}

QJsonObject LauncherApiStreams::subscribeLifecycle()
{
    auto sub = create("instance-lifecycle");
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    const auto weak = std::weak_ptr<Subscription>(sub);
    auto instances = std::make_shared<QSet<BaseInstance*>>();
    auto tasks = std::make_shared<QSet<LaunchTask*>>();
    const auto attach = [this, weak, tasks](LaunchTask* task) {
        auto sub = weak.lock();
        // Finished historical tasks must never produce a new crash popup.
        if (!sub || !task || task->isFinished() || tasks->contains(task)) return;
        auto* instance = task->instance();
        if (!instance) return;
        const auto id = instance->id();
        const auto reference = InstanceObject::referenceFor(instance);
        const auto name = instance->name();
        tasks->insert(task);
        QObject::connect(task, &QObject::destroyed, &sub->context, [tasks, task] { tasks->remove(task); });
        QObject::connect(task, &Task::finished, &sub->context, [this, weak, task, id, reference, name] {
            auto sub = weak.lock();
            if (!sub) return;
            QString console;
            bool consoleTruncated = false;
            const auto model = task->getLogModel();
            // Use the task's own log, independent of selected instance, cleared
            // frontend consoles or subscriptions to other running instances.
            int row = model->rowCount() - 1;
            for (; row >= 0 && console.size() < 65536; --row) {
                const auto line = model->index(row, 0).data().toString();
                consoleTruncated |= line.size() > 16384;
                console.prepend(line.right(16384) + '\n');
            }
            consoleTruncated |= row >= 0 || console.size() > 65536;
            QJsonObject data{ { "instance", id }, { "instanceReference", reference }, { "name", name },
                { "launchId", task->getUid().toString() }, { "startedAt", task->launchStartedAt().toString(Qt::ISODateWithMs) },
                { "finishedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) },
                { "succeeded", task->wasSuccessful() }, { "aborted", task->wasAbortedByUser() || task->getState() == Task::State::AbortedByUser },
                { "gameStarted", task->gameStarted() }, { "reason", task->failReason() },
                { "consoleTruncated", consoleTruncated }, { "console", console.right(65536) } };
            if (task->hasGameExitCode()) data.insert("exitCode", task->gameExitCode());
            append(sub, { { "kind", "instance.finished" }, { "instance", id }, { "instanceReference", reference }, { "data", data } });
        });
    };
    const auto scan = [weak, instances, attach] {
        auto sub = weak.lock();
        if (!sub) return;
        const auto list = APPLICATION->instances();
        for (int index = 0; index < list->count(); ++index) {
            auto instance = list->at(index);
            if (instances->contains(instance)) continue;
            instances->insert(instance);
            QObject::connect(instance, &QObject::destroyed, &sub->context, [instances, instance] { instances->remove(instance); });
            QObject::connect(instance, &BaseInstance::launchTaskChanged, &sub->context, attach);
            attach(instance->getLaunchTask());
        }
    };
    QObject::connect(APPLICATION->instances(), &InstanceList::instancesChanged, &sub->context, scan);
    scan();
    return ApiResult::success(subscriptionJson(sub->id, sub->type, {}));
}

QJsonObject LauncherApiStreams::subscribeMultiplayerLog(const QJsonObject& p)
{
    const auto requested = p.value("backend").toString().trimmed().toLower();
    if (requested != "yukari" && requested != "yukari-connect" && requested != "yukariconnect") {
        return ApiResult::failure(
            "Only YukariConnect provides a native pushed log stream; use multiplayer.log for this backend.", 2);
    }

    auto sub = create("multiplayer-log");
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    sub->instance = "yukari";

    const auto weak = std::weak_ptr<Subscription>(sub);
    auto& yukari = YukariConnect::instance();
    append(sub, { { "kind", "multiplayer.log.reset" },
                  { "backend", "yukari" },
                  { "text", QString::fromUtf8(yukari.fetchLog(false)) } });
    QObject::connect(&yukari, &YukariConnect::logOutput, &sub->context,
        [this, weak](const QString& message) {
            if (const auto sub = weak.lock())
                append(sub, { { "kind", "multiplayer.log.data" }, { "backend", "yukari" }, { "text", message } });
        });
    QObject::connect(&yukari, &YukariConnect::availabilityChanged, &sub->context,
        [this, weak](bool available) {
            if (const auto sub = weak.lock())
                append(sub, { { "kind", "multiplayer.log.availability" },
                              { "backend", "yukari" },
                              { "available", available } });
        });
    return ApiResult::success(subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference));
}

QJsonObject LauncherApiStreams::subscribeTasks(const QJsonObject& p, const QString& sessionId)
{
    auto sub = create("neo-tasks");
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    const auto wanted = p.value("taskId").toString().trimmed();
    const auto runtime = &AsyncTaskRuntime::instance();
    // Resolve both replay and live events with the server-side session. The
    // process-wide signal is public; a task filter is not proof of ownership.
    const auto forward = [this, weak = std::weak_ptr<Subscription>(sub), wanted](const QJsonObject& snapshot) {
        const auto sub = weak.lock();
        if (!sub || (!wanted.isEmpty() && snapshot.value("taskId").toString() != wanted)) return;
        append(sub, { { "kind", "task.snapshot" }, { "task", snapshot },
                      { "instance", snapshot.value("instanceId").toString() },
                      { "instanceReference", snapshot.value("instanceReference").toString() } });
    };
    QObject::connect(runtime, &AsyncTaskRuntime::taskChanged, &sub->context,
        [runtime, sessionId, wanted, forward](const QJsonObject& snapshot) {
            const auto id = snapshot.value("taskId").toString();
            if (id.isEmpty() || (!wanted.isEmpty() && id != wanted)) return;
            const auto result = runtime->status(id, sessionId);
            if (result.value("ok").toBool()) {
                forward(result.value("data").toObject());
                return;
            }
            // Synthetic or already pruned record: only retain public progress and identity.
            QJsonObject progress;
            for (const auto key : { "taskId", "state", "progress", "total", "finished", "instanceId", "instanceReference",
                                    "sourceInstanceId", "sourceInstanceReference", "createdInstanceId", "createdInstanceReference" })
                if (snapshot.contains(key)) progress.insert(key, snapshot.value(key));
            forward(progress);
        });
    const auto tasks = runtime->snapshots(sessionId);
    for (const auto& task : tasks)
        forward(task.toObject());
    return ApiResult::success(subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference));
}

QJsonObject LauncherApiStreams::subscribeMemory(const QJsonObject&)
{
    auto sub = create("memory");
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    auto send = [this, weak = std::weak_ptr<Subscription>(sub)]() {
        const auto sub = weak.lock();
        if (!sub) return;
        const auto total = HardwareInfo::totalRamMiB();
        const auto available = HardwareInfo::availableRamMiB();
        const auto used = total > available ? total - available : 0;
        append(sub, { { "kind", "memory.sample" },
                      { "totalMiB", static_cast<double>(total) },
                      { "availableMiB", static_cast<double>(available) },
                      { "usedMiB", static_cast<double>(used) },
                      { "usedPercent", total ? (static_cast<double>(used) * 100.0 / static_cast<double>(total)) : 0.0 } });
    };
    auto timer = new QTimer(&sub->context);
    QObject::connect(timer, &QTimer::timeout, &sub->context, send);
    timer->start(2000);
    send();
    return ApiResult::success(subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference));
}

QJsonObject LauncherApiStreams::subscribeResources(const QJsonObject& p)
{
    const auto instance = InstanceObject::resolve(p.value("instance").toString()).get();
    if (!instance) return ApiResult::failure("Instance not found.", 2);
    auto sub = create("resources", instance);
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    auto* watcher = new QFileSystemWatcher(&sub->context);
    const QStringList roots{ instance->instanceRoot(), instance->gameRoot(), instance->modsRoot() };
    const QDir gameRoot(instance->gameRoot());
    const auto watchDirectories = [watcher, roots, gameRoot] {
        const auto watched = watcher->directories();
        QSet<QString> paths(roots.cbegin(), roots.cend());
        // Enumerate from a fresh QDir so a previous directory listing cannot hide new folders.
        const QDir current(gameRoot.path());
        for (const auto& name : current.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
            paths.insert(current.filePath(name));
        for (const auto& path : std::as_const(paths))
            if (!watched.contains(path) && QFileInfo(path).isDir())
                watcher->addPath(path);
    };
    const auto weak = std::weak_ptr<Subscription>(sub);
    QObject::connect(APPLICATION->instances(), &InstanceList::instanceRemovalStarting, watcher,
        [watcher, instance](BaseInstance* target) {
            if (target != instance) return;
            const auto paths = watcher->directories();
            if (!paths.isEmpty()) watcher->removePaths(paths);
        });
    QObject::connect(APPLICATION->instances(), &InstanceList::instanceRemovalFailed, watcher,
        [weak, watchDirectories](BaseInstance* target) {
            const auto sub = weak.lock();
            if (sub && sub->model == target && sub->current()) watchDirectories();
        });
    QObject::connect(watcher, &QFileSystemWatcher::directoryChanged, &sub->context,
        [this, weak, watchDirectories, roots](const QString& path) {
            const auto sub = weak.lock();
            if (!sub || !sub->current()) return;
            if (roots.contains(path) || !QFileInfo(path).isDir())
                watchDirectories();
            append(sub, { { "kind", "resource.changed" } });
        });
    watchDirectories();
    return ApiResult::success(subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference));
}

QJsonObject LauncherApiStreams::subscribeFile(const QJsonObject& p)
{
    const auto instance = InstanceObject::resolve(p.value("instance").toString()).get();
    if (!instance) return ApiResult::failure("Instance not found.", 2);
    const auto path = boundedLogPath(instance, p.value("file").toString());
    if (path.isEmpty()) return ApiResult::failure("Log file not found in the instance log directories.", 2);
    auto sub = create("log-file", instance);
    if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
    auto timer = new QTimer(&sub->context);
    const QFileInfo info(path);
    const auto initialOffset = qMax<qint64>(0, info.size() - p.value("tailBytes").toInteger(0));
    QObject::connect(timer, &QTimer::timeout, &sub->context,
        [this, weak = std::weak_ptr<Subscription>(sub), instance = QPointer<BaseInstance>(instance), path,
         offset = initialOffset, born = info.birthTime(), missing = false]() mutable {
            const auto sub = weak.lock();
            if (!sub || !sub->current()) return;
            QFile file(path);
            if (!instance || boundedLogPath(instance, path).isEmpty() || !file.open(QIODevice::ReadOnly)) {
                if (!missing) append(sub, { { "kind", "log.unavailable" } });
                missing = true;
                return;
            }
            const QFileInfo current(path);
            if (missing || current.size() < offset || current.birthTime() != born) {
                offset = 0;
                append(sub, { { "kind", "log.reset" } });
            }
            missing = false;
            born = current.birthTime();
            if (!file.seek(offset)) return;
            const auto bytes = file.read(32768);
            if (bytes.isEmpty()) return;
            append(sub, { { "kind", "log.data" }, { "offset", offset }, { "encoding", "base64" },
                          { "data", QString::fromLatin1(bytes.toBase64()) } });
            offset += bytes.size();
        });
    timer->start(100);
    auto result = subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference);
    result.insert("offset", initialOffset);
    return ApiResult::success(result);
}

QJsonObject LauncherApiStreams::poll(const std::shared_ptr<Subscription>& sub, qint64 after, int limit) const
{
    const auto oldest = sub->events.isEmpty() ? sub->sequence + 1 : sub->events.first().json.value("sequence").toInteger();
    QJsonArray events;
    qint64 next = after;
    qsizetype bytes = 0;
    for (const auto& event : sub->events) {
        const auto sequence = event.json.value("sequence").toInteger();
        if (sequence <= after) continue;
        if (events.size() >= limit || (bytes + event.bytes > 128 * 1024 && !events.isEmpty())) break;
        events.append(event.json);
        bytes += event.bytes;
        next = sequence;
    }
    return { { "subscriptionId", sub->id }, { "events", events }, { "nextCursor", next },
             { "dropped", qMax<qint64>(0, oldest - after - 1) }, { "hasMore", next < sub->sequence } };
}

QJsonArray LauncherApiStreams::notifications()
{
    QJsonArray result;
    for (const auto& sub : m_subscriptions) {
        if (sub->notifyCursor >= sub->sequence) continue;
        const auto batch = poll(sub, sub->notifyCursor, 64);
        sub->notifyCursor = batch.value("nextCursor").toInteger();
        result.append(batch);
    }
    return result;
}

LauncherApiStreams::~LauncherApiStreams() = default;
LauncherApiStreams::LauncherApiStreams(LauncherApi& api)
{
    using namespace ApiSupport;
    const auto instance = string("Installed instance ID, name or uuid:<32hex>.");
    const auto subscription = string("Subscription UUID from a subscribe operation.");
    api.registerOperation(
        { "appearance.subscribe", "Observe Classic appearance revisions, catalogs and native installation tasks.", schema({}), "streams" },
        [this](const QJsonObject&, UserInteraction&) {
            auto service = APPLICATION->themeManager()->appearance();
            service->initialize();
            auto sub = create("appearance");
            if (!sub)
                return ApiResult::failure("At most 16 subscriptions may be active.", 2);
            const auto weak = std::weak_ptr<Subscription>(sub);
            auto state = [this, weak, service] {
                if (auto sub = weak.lock())
                    append(sub, { { "kind", "appearance.state" }, { "data", service->state() } });
            };
            auto catalog = [this, weak, service] {
                if (auto sub = weak.lock())
                    append(
                        sub,
                        { { "kind", "appearance.catalog" }, { "components", service->components() }, { "packages", service->packages() } });
            };
            QObject::connect(service, &AppearanceService::stateChanged, &sub->context, state);
            QObject::connect(service, &AppearanceService::catalogChanged, &sub->context, catalog);
            QObject::connect(service, &AppearanceService::previewFailed, &sub->context, [this, weak](const QString& error) {
                if (auto sub = weak.lock())
                    append(sub, { { "kind", "appearance.preview.failed" }, { "error", error } });
            });
            auto attach = [this, weak](Task* task) {
                auto sub = weak.lock();
                if (!sub)
                    return;
                auto update = [this, weak, task] {
                    if (auto sub = weak.lock())
                        append(sub, { { "kind", "appearance.task" },
                                      { "operationId", task->getUid().toString() },
                                      { "status", task->getStatus() },
                                      { "current", task->getProgress() },
                                      { "total", task->getTotalProgress() },
                                      { "finished", task->isFinished() },
                                      { "succeeded", task->wasSuccessful() },
                                      { "error", task->failReason() } });
                };
                QObject::connect(task, &Task::status, &sub->context, update);
                QObject::connect(task, &Task::progress, &sub->context, update);
                QObject::connect(task, &Task::finished, &sub->context, update);
                update();
            };
            QObject::connect(service, &AppearanceService::taskAdded, &sub->context, attach);
            state();
            catalog();
            for (const auto& task : service->tasks())
                attach(task.get());
            return ApiResult::success(subscriptionJson(sub->id, sub->type, {}));
        });
    api.registerOperation({ "launcher.update.subscribe", "Observe changes to updater markers and bounded log tail; includes the initial state.", schema({}), "streams" },
        [this](const QJsonObject&, UserInteraction&) {
            auto sub = create("launcher-update");
            if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
            auto timer = new QTimer(&sub->context);
            const auto snapshot = launcherUpdateSnapshot();
            append(sub, { { "kind", "launcher.update.state" }, { "data", snapshot } });
            QObject::connect(timer, &QTimer::timeout, &sub->context,
                [this, weak = std::weak_ptr<Subscription>(sub), previous = snapshot]() mutable {
                    if (const auto sub = weak.lock()) {
                        const auto current = launcherUpdateSnapshot();
                        if (current != previous) {
                            previous = current;
                            append(sub, { { "kind", "launcher.update.state" }, { "data", current } });
                        }
                    }
                });
            timer->start(500);
            return ApiResult::success(subscriptionJson(sub->id, sub->type, {}));
        });
    api.registerOperation({ "account.subscribe", "Subscribe to account, authentication activity and default selection changes. Includes an initial snapshot.", schema({}), "streams" },
        [this](const QJsonObject&, UserInteraction&) {
            auto sub = create("accounts");
            if (!sub) return ApiResult::failure("At most 16 subscriptions may be active.", 2);
            const auto changed = [this, weak = std::weak_ptr<Subscription>(sub)] {
                if (const auto sub = weak.lock()) append(sub, { { "kind", "account.snapshot" }, { "data", launcherAccountSnapshot() } });
            };
            const auto list = APPLICATION->accounts();
            QObject::connect(list, &AccountList::listChanged, &sub->context, changed);
            QObject::connect(list, &AccountList::defaultAccountChanged, &sub->context, changed);
            QObject::connect(list, &AccountList::listActivityChanged, &sub->context, changed);
            QObject::connect(list, &QAbstractItemModel::dataChanged, &sub->context, changed);
            changed();
            return ApiResult::success(subscriptionJson(sub->id, sub->type, {}));
        });
    api.registerOperation({ "instance.changes.subscribe", "Observe instance changes after the returned collaboration revision.",
        schema({ { "progressive", ApiSupport::boolean() }, { "preferred", string("First instance to watch during progressive registration.") } }),
        "streams" }, [this, &api](const QJsonObject& p, UserInteraction&) { return subscribeChanges(api.sessionId(), p); });
    api.registerOperation({ "instance.lifecycle.subscribe", "Observe future launch completions across all instances without replaying old failures.",
        schema({}), "streams" }, [this](const QJsonObject&, UserInteraction&) { return subscribeLifecycle(); });
    api.registerOperation({ "instance.console.subscribe", "Subscribe to launch state and console output, including future launches.",
        schema({ { "instance", instance } }, { "instance" }), "streams" },
        [this](const QJsonObject& p, UserInteraction&) { return subscribeConsole(p); });
    api.registerOperation({ "multiplayer.log.subscribe",
        "Subscribe to the native YukariConnect WebSocket log stream.",
        schema({ { "backend", string("Multiplayer backend; YukariConnect is required.") } }, { "backend" }), "streams" },
        [this](const QJsonObject& p, UserInteraction&) { return subscribeMultiplayerLog(p); });
    api.registerOperation({ "neo.task.subscribe", "Replay current task snapshots and push later Neo task updates.",
        schema({ { "taskId", string("Optional task UUID to watch; omit for all tasks.") } }), "streams" },
        [this, &api](const QJsonObject& p, UserInteraction&) { return subscribeTasks(p, api.sessionId()); });
    api.registerOperation({ "runtime.memory.subscribe", "Push current physical memory usage in MiB.",
        schema({}), "streams" },
        [this](const QJsonObject&, UserInteraction&) { return subscribeMemory({}); });
    api.registerOperation({ "instance.resources.subscribe", "Watch an instance's resource directories and push change events.", 
        schema({ { "instance", instance } }, { "instance" }), "streams" },
        [this](const QJsonObject& p, UserInteraction&) { return subscribeResources(p); });
    api.registerOperation({ "instance.log.subscribe", "Follow an existing log file with bounded chunks and rotation/truncation notices.",
        schema({ { "instance", instance }, { "file", string("Log filename or absolute path within instance log roots.") },
            { "tailBytes", QJsonObject{ { "type", "integer" }, { "minimum", 0 }, { "maximum", 1048576 } } } }, { "instance", "file" }), "streams" },
        [this](const QJsonObject& p, UserInteraction&) { return subscribeFile(p); });
    api.registerOperation({ "event.poll", "Read a bounded event batch after a cursor without consuming other clients' history.",
        schema({ { "subscriptionId", subscription }, { "after", QJsonObject{ { "type", "integer" }, { "minimum", 0 } } },
            { "limit", QJsonObject{ { "type", "integer" }, { "minimum", 1 }, { "maximum", 256 } } } }, { "subscriptionId" }), "streams" },
        [this](const QJsonObject& p, UserInteraction&) {
            const auto sub = m_subscriptions.value(p.value("subscriptionId").toString());
            if (!sub) return ApiResult::failure("Subscription not found.", 2);
            const auto after = p.value("after").toInteger(0);
            if (after > sub->sequence) return ApiResult::failure("Cursor is ahead of the subscription.", 2);
            return ApiResult::success(poll(sub, after, p.value("limit").toInt(64)));
        });
    api.registerOperation({ "event.subscriptions", "List active subscriptions in this API session.", schema({}), "streams" },
        [this](const QJsonObject&, UserInteraction&) {
            QJsonArray result;
            for (const auto& sub : m_subscriptions) result.append(subscriptionJson(sub->id, sub->type, sub->instance, sub->instanceReference));
            return ApiResult::success(result);
        });
    api.registerOperation({ "event.unsubscribe", "Close a subscription and discard its buffered events.",
        schema({ { "subscriptionId", subscription } }, { "subscriptionId" }), "streams" },
        [this](const QJsonObject& p, UserInteraction&) {
            return ApiResult::success(QJsonObject{ { "removed", m_subscriptions.remove(p.value("subscriptionId").toString()) } });
        });
}
