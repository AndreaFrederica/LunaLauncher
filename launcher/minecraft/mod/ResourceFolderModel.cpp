#include "ResourceFolderModel.h"
#include <QMessageBox>

#include <QDebug>
#include <QFileInfo>
#include <QHeaderView>
#include <QIcon>
#include <QMenu>
#include <QMimeData>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QPointer>
#include <QStyle>
#include <QThread>
#include <QThreadPool>
#include <QUrl>
#include <utility>

#include "Application.h"
#include "FileSystem.h"

#include "minecraft/mod/tasks/ResourceFolderLoadTask.h"

#include "Json.h"
#include "minecraft/mod/tasks/LocalResourceUpdateTask.h"
#include "modplatform/flame/FlameAPI.h"
#include "modplatform/flame/FlameModIndex.h"
#include "settings/Setting.h"
#include "tasks/Task.h"
#include "ui/dialogs/CustomMessageBox.h"

static QThreadPool& resourceParsePool()
{
    static QThreadPool pool;
    return pool;
}

ResourceFolderModel::ResourceFolderModel(const QDir& dir, BaseInstance* instance, bool is_indexed, bool create_dir, QObject* parent)
    : QAbstractListModel(parent), m_dir(dir), m_instance(instance), m_watcher(this), m_is_indexed(is_indexed)
{
    if (create_dir) {
        FS::ensureFolderPathExists(m_dir.absolutePath());
    }

    m_dir.setFilter(QDir::Readable | QDir::NoDotAndDotDot | QDir::Files | QDir::Dirs);
    m_dir.setSorting(QDir::Name | QDir::IgnoreCase | QDir::LocaleAware);

    m_scanPool.setMaxThreadCount(1);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &ResourceFolderModel::directoryChanged);
    const int available = qMax(1, QThread::idealThreadCount());
    const int requested = APPLICATION_DYN ? APPLICATION->settings()->get("NumberOfConcurrentTasks").toInt() : available;
    resourceParsePool().setMaxThreadCount(qBound(1, requested, available));
}

ResourceFolderModel::~ResourceFolderModel()
{
    m_scanPool.clear();
    for (const auto& task : std::as_const(m_active_parse_tasks))
        task->abort();
    // Drain only this model's running parsers. Queued jobs must not start after teardown.
    {
        QWriteLocker guard(&m_parseLifetime->lock);
        m_parseLifetime->closed = true;
    }
    m_scanPool.waitForDone();
}

bool ResourceFolderModel::startWatching(const QStringList& paths)
{
    // Remove orphaned metadata next time
    m_first_folder_load = true;
    m_loaded = false;

    if (m_is_watching)
        return false;

    auto couldnt_be_watched = m_watcher.addPaths(paths);
    for (auto path : paths) {
        if (couldnt_be_watched.contains(path))
            qDebug() << "Failed to start watching" << path;
        else
            qDebug() << "Started watching" << path;
    }

    update();

    m_is_watching = !m_is_watching;
    return m_is_watching;
}

bool ResourceFolderModel::stopWatching(const QStringList& paths)
{
    if (!m_is_watching)
        return false;

    auto couldnt_be_stopped = m_watcher.removePaths(paths);
    for (auto path : paths) {
        if (couldnt_be_stopped.contains(path))
            qDebug() << "Failed to stop watching" << path;
        else
            qDebug() << "Stopped watching" << path;
    }

    m_is_watching = !m_is_watching;
    return !m_is_watching;
}

bool ResourceFolderModel::installResource(QString original_path)
{
    // NOTE: fix for GH-1178: remove trailing slash to avoid issues with using the empty result of QFileInfo::fileName
    original_path = FS::NormalizePath(original_path);
    QFileInfo file_info(original_path);

    if (!file_info.exists() || !file_info.isReadable()) {
        qWarning() << "Caught attempt to install non-existing file or file-like object:" << original_path;
        return false;
    }
    qDebug() << "Installing:" << file_info.absoluteFilePath();

    Resource resource(file_info);
    if (!resource.valid()) {
        qWarning() << original_path << "is not a valid resource. Ignoring it.";
        return false;
    }

    auto new_path = FS::NormalizePath(m_dir.filePath(file_info.fileName()));
    if (original_path == new_path) {
        qWarning() << "Overwriting the mod (" << original_path << ") with itself makes no sense...";
        return false;
    }

    switch (resource.type()) {
        case ResourceType::SINGLEFILE:
        case ResourceType::ZIPFILE:
        case ResourceType::LITEMOD: {
            if (QFile::exists(new_path) || QFile::exists(new_path + QString(".disabled"))) {
                if (!FS::deletePath(new_path)) {
                    qCritical() << "Cleaning up new location (" << new_path << ") was unsuccessful!";
                    return false;
                }
                qDebug() << new_path << "has been deleted.";
            }

            if (!QFile::copy(original_path, new_path)) {
                qCritical() << "Copy from" << original_path << "to" << new_path << "has failed.";
                return false;
            }

            FS::updateTimestamp(new_path);

            QFileInfo new_path_file_info(new_path);
            resource.setFile(new_path_file_info);

            if (!m_is_watching)
                return update();

            return true;
        }
        case ResourceType::FOLDER: {
            if (QFile::exists(new_path)) {
                qDebug() << "Ignoring folder '" << original_path << "', it would merge with" << new_path;
                return false;
            }

            if (!FS::copy(original_path, new_path)()) {
                qWarning() << "Copy of folder from" << original_path << "to" << new_path << "has (potentially partially) failed.";
                return false;
            }

            QFileInfo newpathInfo(new_path);
            resource.setFile(newpathInfo);

            if (!m_is_watching)
                return update();

            return true;
        }
        default:
            break;
    }
    return false;
}

void ResourceFolderModel::installResourceWithFlameMetadata(QString path, ModPlatform::IndexedVersion& vers)
{
    auto install = [this, path] { installResource(std::move(path)); };
    if (vers.addonId.isValid()) {
        ModPlatform::IndexedPack pack{
            vers.addonId,
            ModPlatform::ResourceProvider::FLAME,
        };

        auto response = std::make_shared<QByteArray>();
        auto job = FlameAPI().getProject(vers.addonId.toString(), response);
        connect(job.get(), &Task::failed, this, install);
        connect(job.get(), &Task::aborted, this, install);
        connect(job.get(), &Task::succeeded, [response, this, &vers, install, &pack] {
            QJsonParseError parse_error{};
            QJsonDocument doc = QJsonDocument::fromJson(*response, &parse_error);
            if (parse_error.error != QJsonParseError::NoError) {
                qWarning() << "Error while parsing JSON response for mod info at" << parse_error.offset
                           << "reason:" << parse_error.errorString();
                qDebug() << *response;
                return;
            }
            try {
                auto obj = Json::requireObject(Json::requireObject(doc), "data");
                FlameMod::loadIndexedPack(pack, obj);
            } catch (const JSONValidationError& e) {
                qDebug() << doc;
                qWarning() << "Error while reading mod info:" << e.cause();
            }
            LocalResourceUpdateTask update_metadata(indexDir(), pack, vers);
            connect(&update_metadata, &Task::finished, this, install);
            update_metadata.start();
        });

        job->start();
    } else {
        install();
    }
}

bool ResourceFolderModel::uninstallResource(const QString& file_name, bool preserve_metadata)
{
    for (auto& resource : m_resources) {
        auto resourceFileInfo = resource->fileinfo();
        auto resourceFileName = resource->fileinfo().fileName();
        if (!resource->enabled() && resourceFileName.endsWith(".disabled")) {
            resourceFileName.chop(9);
        }

        if (resourceFileName == file_name) {
            auto res = resource->destroy(indexDir(), preserve_metadata, false);

            update();

            return res;
        }
    }
    return false;
}

bool ResourceFolderModel::deleteResources(const QModelIndexList& indexes)
{
    if (indexes.isEmpty())
        return true;

    for (auto i : indexes) {
        if (i.column() != 0)
            continue;

        auto& resource = m_resources.at(i.row());
        resource->destroy(indexDir());
    }

    update();

    return true;
}

void ResourceFolderModel::deleteMetadata(const QModelIndexList& indexes)
{
    if (indexes.isEmpty())
        return;

    for (auto i : indexes) {
        if (i.column() != 0)
            continue;

        auto& resource = m_resources.at(i.row());
        resource->destroyMetadata(indexDir());
    }

    update();
}

bool ResourceFolderModel::setUpdateLock(const QModelIndexList& indexes, EnableAction action)
{
    QList<Resource::Ptr> targets;
    QSet<int> seen;
    for (const auto& idx : indexes) {
        if (idx.model() != this || !validateIndex(idx))
            return false;
        if (!seen.contains(idx.row())) {
            seen.insert(idx.row());
            targets.append(m_resources.at(idx.row()));
        }
    }

    bool success = true;
    const auto folder = indexDir();
    const QPointer<ResourceFolderModel> guard(this);
    for (const auto& resource : std::as_const(targets)) {
        if (!guard)
            return false;
        const auto meta = resource->metadata();
        if (!meta)
            continue;
        const int row = m_resources_index.value(resource->internal_id(), -1);
        if (row < 0 || row >= size() || m_resources.at(row).get() != resource.get()) {
            success = false;
            continue;
        }
        const bool locked = action == EnableAction::TOGGLE ? !meta->lockUpdate : action == EnableAction::ENABLE;
        // Validate the on-disk identity even when the cached lock matches.
        if (!Metadata::setUpdateLock(folder, *meta, locked)) {
            success = false;
            continue;
        }
        if (locked == meta->lockUpdate)
            continue;
        auto updated = *meta;
        updated.lockUpdate = locked;
        resource->setMetadata(updated);
        emit dataChanged(index(row, 0), index(row, columnCount({}) - 1));
    }
    return success;
}

bool ResourceFolderModel::setResourceEnabled(const QModelIndexList& indexes, EnableAction action)
{
    // Both the modal prompt and dataChanged handlers can refresh the directory.
    struct Target {
        QString id;
        Resource::Ptr resource;
    };
    QList<Target> targets;
    QSet<QString> selected;
    for (const auto& idx : indexes) {
        if (idx.column() != 0)
            continue;
        if (idx.model() != this || !validateIndex(idx))
            return false;
        const auto& resource = m_resources.at(idx.row());
        const auto id = resource->internal_id();
        if (!selected.contains(id)) {
            selected.insert(id);
            targets.append(Target{ id, resource });
        }
    }
    if (targets.isEmpty())
        return true;

    const QPointer<ResourceFolderModel> guard(this);
    if (m_instance != nullptr && m_instance->isRunning()) {
        auto response =
            CustomMessageBox::selectable(nullptr, tr("Confirm toggle"),
                                         tr("If you enable/disable this resource while the game is running it may crash your game.\n"
                                            "Are you sure you want to do this?"),
                                         QMessageBox::Warning, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                ->exec();

        if (!guard || response != QMessageBox::Yes)
            return false;
    }

    auto currentRow = [this](const Target& target) {
        const int row = m_resources_index.value(target.id, -1);
        return row >= 0 && row < m_resources.size() && m_resources.at(row).get() == target.resource.get()
                && target.resource->internal_id() == target.id ? row : -1;
    };
    for (const auto& target : std::as_const(targets)) {
        if (currentRow(target) < 0)
            return false;
    }

    bool succeeded = true;
    for (const auto& target : std::as_const(targets)) {
        if (!guard)
            return false;
        const int row = currentRow(target);
        if (row < 0)
            return false;
        const auto& resource = target.resource;

        // Preserve the row, but change its ID
        auto old_id = resource->internal_id();
        if (!resource->enable(action)) {
            succeeded = false;
            continue;
        }

        auto new_id = resource->internal_id();

        m_resources_index.remove(old_id);
        m_resources_index[new_id] = row;

        if (resource->isResolving()) {
            const int ticket = resource->resolutionTicket();
            resource->setResolving(false, -1);
            if (auto task = m_active_parse_tasks.value(ticket))
                task->abort();
            resolveResource(resource);
        }

        emit dataChanged(index(row, 0), index(row, columnCount(QModelIndex()) - 1));
    }

    return succeeded;
}

static QMutex s_update_task_mutex;
bool ResourceFolderModel::update()
{
    // We hold a lock here to prevent race conditions on the m_current_update_task reset.
    QMutexLocker lock(&s_update_task_mutex);

    // Already updating, so we schedule a future update and return.
    if (m_current_update_task) {
        m_scheduled_update = true;
        return false;
    }

    m_current_update_task.reset(createUpdateTask());
    if (!m_current_update_task)
        return false;

    const auto scan = m_current_update_task;
    auto finish = [this] {
        m_current_update_task.reset();
        if (std::exchange(m_scheduled_update, false))
            update();
        else
            emit updateFinished();
    };
    connect(scan.get(), &Task::succeeded, this, &ResourceFolderModel::onUpdateSucceeded, Qt::QueuedConnection);
    connect(scan.get(), &Task::failed, this, &ResourceFolderModel::onUpdateFailed, Qt::QueuedConnection);
    connect(scan.get(), &Task::finished, this, finish, Qt::QueuedConnection);

    // Queue both I/O stages explicitly: the sequential task dispatcher starts children
    // on their QObject thread, which for these tasks is the model thread.
    auto startScan = [this, scan] { m_scanPool.start([scan] { scan->start(); }); };
    if (Task::Ptr migration{ createPreUpdateTask() }; migration) {
        connect(migration.get(), &Task::succeeded, this, startScan, Qt::QueuedConnection);
        auto skipScan = [this, finish] {
            onUpdateFailed();
            finish();
        };
        connect(migration.get(), &Task::failed, this, skipScan, Qt::QueuedConnection);
        connect(migration.get(), &Task::aborted, this, skipScan, Qt::QueuedConnection);
        m_scanPool.start([migration] { migration->start(); });
    } else {
        startScan();
    }

    return true;
}

void ResourceFolderModel::resolveResource(Resource::Ptr res)
{
    if (!res->shouldResolve()) {
        return;
    }

    Task::Ptr task{ createParseTask(*res) };
    if (!task)
        return;

    int ticket = m_next_resolution_ticket.fetch_add(1);

    res->setResolving(true, ticket);
    m_active_parse_tasks.insert(ticket, task);

    // An aborted task can already have queued its result before the file was replaced.
    auto isCurrent = [this, ticket, res, id = res->internal_id(), path = res->fileinfo().absoluteFilePath()] {
        const int row = m_resources_index.value(id, -1);
        return row >= 0 && row < m_resources.size() && m_resources.at(row).get() == res.get()
            && res->resolutionTicket() == ticket && res->internal_id() == id && res->fileinfo().absoluteFilePath() == path;
    };
    connect(
        task.get(), &Task::succeeded, this, [this, ticket, res, isCurrent] {
            if (isCurrent())
                onParseSucceeded(ticket, res->internal_id());
        },
        Qt::ConnectionType::QueuedConnection);
    connect(
        task.get(), &Task::failed, this, [this, ticket, res, isCurrent] {
            if (isCurrent())
                onParseFailed(ticket, res->internal_id());
        },
        Qt::ConnectionType::QueuedConnection);
    connect(
        task.get(), &Task::finished, this,
        [this, ticket, isCurrent, res] {
            if (!m_active_parse_tasks.remove(ticket))
                return;
            if (isCurrent() && res->isResolving())
                res->setResolving(false, -1);
            --m_submittedParses;
            dispatchParses();
            emit parseFinished();
        },
        Qt::ConnectionType::QueuedConnection);

    m_pendingParses.enqueue(ticket);
    dispatchParses();
}

void ResourceFolderModel::dispatchParses()
{
    // Bound each directory's queue in the shared pool so a large mod list cannot
    // put thousands of tasks ahead of a newly opened resource page.
    auto& pool = resourceParsePool();
    while (!m_pendingParses.isEmpty() && m_submittedParses < pool.maxThreadCount()) {
        const auto task = m_active_parse_tasks.value(m_pendingParses.dequeue());
        ++m_submittedParses;
        pool.start([lifetime = m_parseLifetime, task] {
            QReadLocker guard(&lifetime->lock);
            if (!lifetime->closed)
                task->start();
        });
    }
}

void ResourceFolderModel::onUpdateSucceeded()
{
    auto update_results = static_cast<ResourceFolderLoadTask*>(m_current_update_task.get())->result();

    applyUpdates(update_results->resources);
    m_first_folder_load = false;
    m_loaded = true;
}

void ResourceFolderModel::onParseSucceeded(int ticket, QString resource_id)
{
    auto iter = m_active_parse_tasks.constFind(ticket);
    if (iter == m_active_parse_tasks.constEnd() || !m_resources_index.contains(resource_id))
        return;

    int row = m_resources_index[resource_id];
    m_resources.at(row)->finishResolution(ticket);
    emit dataChanged(index(row), index(row, columnCount(QModelIndex()) - 1));
}

Task* ResourceFolderModel::createUpdateTask()
{
    auto index_dir = indexDir();
    auto task = new ResourceFolderLoadTask(dir(), index_dir, m_is_indexed, m_first_folder_load, resourceFactory());
    return task;
}

bool ResourceFolderModel::hasPendingParseTasks() const
{
    return !m_active_parse_tasks.isEmpty();
}

void ResourceFolderModel::directoryChanged(QString path)
{
    update();
}

Qt::DropActions ResourceFolderModel::supportedDropActions() const
{
    // copy from outside, move from within and other resource lists
    return Qt::CopyAction | Qt::MoveAction;
}

Qt::ItemFlags ResourceFolderModel::flags(const QModelIndex& index) const
{
    Qt::ItemFlags defaultFlags = QAbstractListModel::flags(index);
    auto flags = defaultFlags | Qt::ItemIsDropEnabled;
    if (index.isValid())
        flags |= Qt::ItemIsUserCheckable;
    return flags;
}

QStringList ResourceFolderModel::mimeTypes() const
{
    QStringList types;
    types << "text/uri-list";
    return types;
}

bool ResourceFolderModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int, int, const QModelIndex&)
{
    if (action == Qt::IgnoreAction) {
        return true;
    }

    // check if the action is supported
    if (!data || !(action & supportedDropActions())) {
        return false;
    }

    // files dropped from outside?
    if (data->hasUrls()) {
        auto urls = data->urls();
        for (auto url : urls) {
            // only local files may be dropped...
            if (!url.isLocalFile()) {
                continue;
            }
            // TODO: implement not only copy, but also move
            // FIXME: handle errors here
            installResource(url.toLocalFile());
        }
        return true;
    }
    return false;
}

bool ResourceFolderModel::validateIndex(const QModelIndex& index) const
{
    if (!index.isValid())
        return false;

    int row = index.row();
    if (row < 0 || row >= m_resources.size())
        return false;

    return true;
}

// HACK: all subclasses need to call this to have the whole row painted
// and they only delegate to the superclass for compatible columns
QBrush ResourceFolderModel::rowBackground(int row) const
{
    if (APPLICATION->settings()->get("ShowModIncompat").toBool() && m_resources[row]->hasIssues()) {
        return { QColor(255, 0, 0, 40) };
    } else {
        return {};
    }
}

QVariant ResourceFolderModel::data(const QModelIndex& index, int role) const
{
    if (!validateIndex(index))
        return {};

    int row = index.row();
    int column = index.column();
    if (column == VersionColumn && role == Qt::DisplayRole)
        return at(index.row()).version();
    if (column == FileNameColumn && role == Qt::DisplayRole)
        return at(index.row()).fileinfo().fileName();

    switch (role) {
        case Qt::BackgroundRole:
            return rowBackground(row);
        case Qt::DisplayRole:
            switch (column) {
                case NameColumn:
                    return m_resources[row]->name();
                case DateColumn:
                    return m_resources[row]->dateTimeChanged();
                case ProviderColumn:
                    return m_resources[row]->provider();
                case SizeColumn:
                    return m_resources[row]->sizeStr();
                default:
                    return {};
            }
        case Qt::ToolTipRole: {
            QString tooltip = m_resources[row]->internal_id();

            if (column == NameColumn) {
                if (APPLICATION->settings()->get("ShowModIncompat").toBool()) {
                    for (const QString& issue : at(row).issues()) {
                        tooltip += "\n" + issue;
                    }
                }

                if (at(row).isSymLinkUnder(instDirPath())) {
                    tooltip +=
                        m_resources[row]->internal_id() +
                        tr("\nWarning: This resource is symbolically linked from elsewhere. Editing it will also change the original."
                           "\nCanonical Path: %1")
                            .arg(at(row).fileinfo().canonicalFilePath());
                }

                if (at(row).isMoreThanOneHardLink()) {
                    tooltip += tr("\nWarning: This resource is hard linked elsewhere. Editing it will also change the original.");
                }
            }

            return tooltip;
        }
        case Qt::DecorationRole: {
            if (column == NameColumn) {
                if (APPLICATION->settings()->get("ShowModIncompat").toBool() && at(row).hasIssues()) {
                    return QIcon::fromTheme("status-bad");
                } else if (at(row).isSymLinkUnder(instDirPath()) || at(row).isMoreThanOneHardLink()) {
                    return QIcon::fromTheme("status-yellow");
                }
            }

            return {};
        }
        case Qt::CheckStateRole:
            if (column == ActiveColumn)
                return m_resources[row]->enabled() ? Qt::Checked : Qt::Unchecked;
            return {};
        default:
            return {};
    }
}

bool ResourceFolderModel::setData(const QModelIndex& index, [[maybe_unused]] const QVariant& value, int role)
{
    int row = index.row();
    if (row < 0 || row >= rowCount(index.parent()) || !index.isValid())
        return false;

    if (role == Qt::CheckStateRole) {
        return setResourceEnabled({ index }, EnableAction::TOGGLE);
    }

    return false;
}

QVariant ResourceFolderModel::headerData(int section, [[maybe_unused]] Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && section == VersionColumn) {
        if (role == Qt::DisplayRole)
            return columnNames().at(section);
        if (role == Qt::ToolTipRole)
            return tr("The version of the resource.");
    }
    if (orientation == Qt::Horizontal && section == FileNameColumn) {
        if (role == Qt::DisplayRole)
            return columnNames().at(section);
        if (role == Qt::ToolTipRole)
            return tr("The file name of the resource.");
    }
    switch (role) {
        case Qt::DisplayRole:
            switch (section) {
                case ActiveColumn:
                case NameColumn:
                case DateColumn:
                case ProviderColumn:
                case SizeColumn:
                    return columnNames().at(section);
                default:
                    return {};
            }
        case Qt::ToolTipRole: {
            //: Here, resource is a generic term for external resources, like Mods, Resource Packs, Shader Packs, etc.
            switch (section) {
                case ActiveColumn:
                    return tr("Is the resource enabled?");
                case NameColumn:
                    return tr("The name of the resource.");
                case DateColumn:
                    return tr("The date and time this resource was last changed (or added).");
                case ProviderColumn:
                    return tr("The source provider of the resource.");
                case SizeColumn:
                    return tr("The size of the resource.");
                default:
                    return {};
            }
        }
        default:
            break;
    }

    return {};
}

void ResourceFolderModel::setupHeaderAction(QAction* act, int column)
{
    Q_ASSERT(act);

    act->setText(columnNames().at(column));
}

void ResourceFolderModel::saveColumns(QTreeView* tree)
{
    const auto prefix = QString("UI/%1_Page/").arg(id());
    auto settings = m_instance->settings();
    auto header = tree->header();
    auto sizes = Json::toMap(settings->get(prefix + "ColumnSizes").toString());
    QStringList order;
    for (int i = 0; i < header->count(); ++i) {
        order.append(m_column_names.value(header->logicalIndex(i)));
        if (!header->isSectionHidden(i) && header->sectionResizeMode(i) == QHeaderView::Interactive)
            sizes[m_column_names.at(i)] = header->sectionSize(i);
    }
    settings->set(prefix + "ColumnSizes", Json::fromMap(sizes));
    settings->set(prefix + "ColumnOrder", order.join('|'));
    const auto sort = m_column_names.value(header->sortIndicatorSection());
    if (tree->isSortingEnabled() && !sort.isEmpty())
        settings->set(prefix + "SortColumn", sort + (header->sortIndicatorOrder() == Qt::AscendingOrder ? " ^" : " v"));
    else
        settings->reset(prefix + "SortColumn");
}

namespace {
class ResourceNameDelegate final : public QStyledItemDelegate {
   public:
    explicit ResourceNameDelegate(QTreeView* tree) : QStyledItemDelegate(tree), m_tree(tree) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        if (m_tree->property("showResourceImages").toBool())
            size.setHeight(qMax(size.height(), 38));
        return size;
    }

   protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (!m_tree->property("showResourceImages").toBool())
            return;
        auto image = index.data(ResourceFolderModel::ThumbnailRole).value<QPixmap>();
        if (image.isNull())
            return;
        const auto status = option->icon;
        const QSize extent(status.isNull() ? 32 : 52, 32);
        if (!status.isNull()) {
            const auto ratio = m_tree->devicePixelRatioF();
            QPixmap combined(extent * ratio);
            combined.setDevicePixelRatio(ratio);
            combined.fill(Qt::transparent);
            QPainter painter(&combined);
            const bool rtl = option->direction == Qt::RightToLeft;
            painter.drawPixmap(QRect(rtl ? 20 : 0, 0, 32, 32), image, image.rect());
            status.paint(&painter, QRect(rtl ? 0 : 36, 8, 16, 16));
            painter.end();
            image = combined;
        }
        option->features |= QStyleOptionViewItem::HasDecoration;
        option->decorationSize = extent;
        option->icon = QIcon(image);
    }

   private:
    QTreeView* m_tree;
};

// The old Qt header stores logical indexes, not names. Keep these independent of current model enums.
QStringList legacyResourceColumns(const QString& page)
{
    if (page == "mods" || page == "coremods" || page == "nilmods")
        return { "Enable", "Image", "Name", "Version", "Last Modified", "Provider", "Size", "Side", "Loaders",
                 "Minecraft Versions", "Release Type", "Requires", "Required By" };
    if (page == "datapacks")
        return { "Enable", "Image", "Name", "Pack Format", "Last Modified" };
    if (page == "resourcepacks")
        return { "Enable", "Image", "Name", "Pack Format", "Last Modified", "Provider", "Size" };
    if (page == "texturepacks")
        return { "Enable", "Image", "Name", "Last Modified", "Provider", "Size" };
    if (page == "plugins")
        return { "Enable", "Image", "Name", "Version", "Size" };
    if (page == "customplayermodels")
        return { "Name", "Author", "Version", "Last Modified", "Size" };
    if (page == "yesstevemodels")
        return { "Name", "Author", "Last Modified", "Size" };
    if (page == "schematics")
        return { "Name", "Format", "Dimensions", "Last Modified", "Size" };
    return { "Enable", "Name", "Last Modified", "Provider", "Size" };
}
}  // namespace

void ResourceFolderModel::loadColumns(QTreeView* tree)
{
    auto const stateSettingName = QString("UI/%1_Page/Columns").arg(id());
    auto const overrideSettingName = QString("UI/%1_Page/ColumnsOverride").arg(id());
    auto const visibilitySettingName = QString("UI/%1_Page/ColumnsVisibility").arg(id());

    auto settings = m_instance->settings();
    auto header = tree->header();
    const auto prefix = QString("UI/%1_Page/").arg(id());
    auto order = settings->getOrRegisterSetting(prefix + "ColumnOrder", "")->get().toString().split('|', Qt::SkipEmptyParts);
    auto sizes = Json::toMap(settings->getOrRegisterSetting(prefix + "ColumnSizes", "{}")->get().toString());
    auto sort = settings->getOrRegisterSetting(prefix + "SortColumn", "")->get().toString();
    auto legacy = settings->getOrRegisterSetting(stateSettingName, "")->get().toByteArray();
    if (order.isEmpty() && legacy.isEmpty() && (id() == "coremods" || id() == "nilmods"))
        legacy = settings->getOrRegisterSetting("UI/mods_Page/Columns", "")->get().toByteArray();
    bool migrated = false;
    if (order.isEmpty() && !legacy.isEmpty()) {
        const auto names = legacyResourceColumns(id());
        QStandardItemModel oldModel(0, names.size());
        QHeaderView oldHeader(Qt::Horizontal);
        oldHeader.setModel(&oldModel);
        if (oldHeader.restoreState(QByteArray::fromBase64(legacy)) && oldHeader.count() == names.size()) {
            for (int visual = 0; visual < oldHeader.count(); ++visual) {
                const int logical = oldHeader.logicalIndex(visual);
                const auto name = names.value(logical);
                if (!m_column_names.contains(name) || order.contains(name))
                    continue;
                order.append(name);
                oldHeader.showSection(logical);
                if (!sizes.contains(name) && oldHeader.sectionResizeMode(logical) == QHeaderView::Interactive)
                    sizes[name] = oldHeader.sectionSize(logical);
            }
            const auto key = names.value(oldHeader.sortIndicatorSection());
            if (sort.isEmpty() && m_column_names.contains(key))
                sort = key + (oldHeader.sortIndicatorOrder() == Qt::AscendingOrder ? " ^" : " v");
            migrated = !order.isEmpty();
        }
    }
    int target = 0;
    for (const auto& name : order) {
        const int logical = m_column_names.indexOf(name);
        if (logical >= 0 && header->visualIndex(logical) >= target)
            header->moveSection(header->visualIndex(logical), target++);
    }
    for (int i = 0; i < m_column_names.size(); ++i) {
        const int width = sizes.value(m_column_names.at(i)).toInt();
        if (width > 0 && width <= header->maximumSectionSize() && header->sectionResizeMode(i) == QHeaderView::Interactive)
            header->resizeSection(i, width);
    }
    const bool descending = sort.endsWith(" v");
    const int column = descending || sort.endsWith(" ^") ? m_column_names.indexOf(sort.chopped(2)) : -1;
    tree->sortByColumn(column < 0 ? m_column_names.indexOf("Name") : column,
                       column >= 0 && descending ? Qt::DescendingOrder : Qt::AscendingOrder);
    if (migrated)
        saveColumns(tree);

    if (supportsImage())
        tree->setItemDelegateForColumn(m_column_names.indexOf("Name"), new ResourceNameDelegate(tree));
    auto setVisible = [this, tree](QVariant value) {
        auto visibility = Json::toMap(value.toString());
        if (supportsImage() && tree->property("showResourceImages").toBool() != visibility.value("Image", true).toBool()) {
            tree->setProperty("showResourceImages", visibility.value("Image", true).toBool());
            tree->doItemsLayout();
            tree->viewport()->update();
        }
        // Legacy plugin pages saved the version toggle under the base model's Provider key.
        if (id() == "plugins" && visibility.contains("Provider") && !visibility.contains("PluginColumnsV2"))
            visibility["Version"] = visibility.value("Provider");
        for (auto i = 0; i < m_column_names.size(); ++i) {
            if (m_columnsHideable[i]) {
                auto name = m_column_names[i];
                tree->setColumnHidden(i, !visibility.value(name, visibility.value(m_column_names_translated.value(i), false)).toBool());
            }
        }
    };

    auto const defaultValue = Json::fromMap({
        { "Image", true },
        { "Version", true },
        { "Last Modified", true },
        { "Provider", true },
        { "Pack Format", true },
    });
    auto gate = settings->getOrRegisterSetting(overrideSettingName, false);
    auto global = APPLICATION->settings()->getOrRegisterSetting(visibilitySettingName, defaultValue);
    auto local = settings->getOrRegisterSetting(visibilitySettingName, "");
    auto refresh = [gate, global, local, setVisible] {
        const auto value = local->get();
        setVisible(gate->get().toBool() && !value.toString().isEmpty() ? value : global->get());
    };
    connect(gate.get(), &Setting::SettingChanged, tree, refresh);
    connect(global.get(), &Setting::SettingChanged, tree, refresh);
    connect(local.get(), &Setting::SettingChanged, tree, refresh);
    refresh();
}

QMenu* ResourceFolderModel::createHeaderContextMenu(QTreeView* tree)
{
    auto menu = new QMenu(tree);

    {  // action to decide if the visibility is per instance or not
        auto act = new QAction(tr("Override Columns Visibility"), menu);
        auto const overrideSettingName = QString("UI/%1_Page/ColumnsOverride").arg(id());

        act->setCheckable(true);
        act->setChecked(m_instance->settings()->getOrRegisterSetting(overrideSettingName, false)->get().toBool());

        connect(act, &QAction::toggled, tree, [this, overrideSettingName](bool toggled) {
            const auto key = QString("UI/%1_Page/ColumnsVisibility").arg(id());
            if (toggled && m_instance->settings()->get(key).toString().isEmpty())
                m_instance->settings()->set(key, APPLICATION->settings()->get(key));
            m_instance->settings()->set(overrideSettingName, toggled);
        });

        menu->addAction(act);
    }
    menu->addSeparator()->setText(tr("Show / Hide Columns"));

    if (supportsImage()) {
        auto image = menu->addAction(tr("Image"));
        image->setCheckable(true);
        image->setChecked(tree->property("showResourceImages").toBool());
        connect(image, &QAction::toggled, tree, [this](bool checked) {
            const auto prefix = QString("UI/%1_Page/").arg(id());
            auto settings = m_instance->settings();
            if (!settings->get(prefix + "ColumnsOverride").toBool())
                settings = APPLICATION->settings();
            const auto key = prefix + "ColumnsVisibility";
            auto visibility = Json::toMap(settings->get(key).toString());
            visibility["Image"] = checked;
            settings->set(key, Json::fromMap(visibility));
        });
    }

    for (int col = 0; col < columnCount(); ++col) {
        // Skip creating actions for columns that should not be hidden
        if (!m_columnsHideable.at(col))
            continue;
        auto act = new QAction(menu);
        setupHeaderAction(act, col);

        act->setCheckable(true);
        act->setChecked(!tree->isColumnHidden(col));

        connect(act, &QAction::toggled, tree, [this, col, tree](bool toggled) {
            const auto prefix = QString("UI/%1_Page/").arg(id());
            auto settings = m_instance->settings();
            if (!settings->get(prefix + "ColumnsOverride").toBool())
                settings = APPLICATION->settings();
            const auto key = prefix + "ColumnsVisibility";
            auto visibility = Json::toMap(settings->get(key).toString());
            if (id() == "plugins" && !visibility.contains("PluginColumnsV2")) {
                if (visibility.contains("Provider"))
                    visibility["Version"] = visibility.value("Provider");
                visibility["PluginColumnsV2"] = true;
            }
            visibility[m_column_names.at(col)] = toggled;
            settings->set(key, Json::fromMap(visibility));
            for (int c = 0; c < columnCount(); ++c) {
                if (m_column_resize_modes.at(c) == QHeaderView::ResizeToContents)
                    tree->resizeColumnToContents(c);
            }
            saveColumns(tree);
        });

        menu->addAction(act);
    }

    return menu;
}

QSortFilterProxyModel* ResourceFolderModel::createFilterProxyModel(QObject* parent)
{
    return new ProxyModel(parent);
}

SortType ResourceFolderModel::columnToSortKey(size_t column) const
{
    Q_ASSERT(m_column_sort_keys.size() == columnCount());
    return m_column_sort_keys.at(column);
}

/* Standard Proxy Model for createFilterProxyModel */
bool ResourceFolderModel::ProxyModel::filterAcceptsRow(int source_row, [[maybe_unused]] const QModelIndex& source_parent) const
{
    auto* model = qobject_cast<ResourceFolderModel*>(sourceModel());
    if (!model)
        return true;

    const auto& resource = model->at(source_row);

    return resource.applyFilter(filterRegularExpression());
}

bool ResourceFolderModel::ProxyModel::lessThan(const QModelIndex& source_left, const QModelIndex& source_right) const
{
    auto* model = qobject_cast<ResourceFolderModel*>(sourceModel());
    if (!model || !source_left.isValid() || !source_right.isValid() || source_left.column() != source_right.column()) {
        return QSortFilterProxyModel::lessThan(source_left, source_right);
    }

    // we are now guaranteed to have two valid indexes in the same column... we love the provided invariants unconditionally and
    // proceed.

    auto column_sort_key = model->columnToSortKey(source_left.column());
    auto const& resource_left = model->at(source_left.row());
    auto const& resource_right = model->at(source_right.row());

    auto compare_result = resource_left.compare(resource_right, column_sort_key);
    if (compare_result == 0)
        return QSortFilterProxyModel::lessThan(source_left, source_right);

    return compare_result < 0;
}

QString ResourceFolderModel::instDirPath() const
{
    return QFileInfo(m_instance->instanceRoot()).absoluteFilePath();
}

void ResourceFolderModel::onParseFailed(int ticket, QString resource_id)
{
    auto iter = m_active_parse_tasks.constFind(ticket);
    if (iter == m_active_parse_tasks.constEnd() || !m_resources_index.contains(resource_id))
        return;

    auto removed_index = m_resources_index[resource_id];
    auto removed_it = m_resources.begin() + removed_index;
    Q_ASSERT(removed_it != m_resources.end());

    beginRemoveRows(QModelIndex(), removed_index, removed_index);
    m_resources.erase(removed_it);

    rebuildResourceIndex();
    endRemoveRows();
}

void ResourceFolderModel::rebuildResourceIndex()
{
    m_resources_index.clear();
    for (int row = 0; row < m_resources.size(); ++row)
        m_resources_index.insert(m_resources.at(row)->internal_id(), row);
}

void ResourceFolderModel::applyUpdates(QMap<QString, Resource::Ptr>& new_resources)
{
    // API callers can rename a loaded Resource via enable() without going through
    // setResourceEnabled(). Diff the live IDs, not stale keys that may now point
    // at a neighbour after a removal. Repair the index before notifying views.
    QSet<QString> current_set;
    current_set.reserve(m_resources.size());
    QSet<QString> renamed;
    for (int row = 0; row < m_resources.size(); ++row) {
        const auto id = m_resources.at(row)->internal_id();
        current_set.insert(id);
        if (m_resources_index.value(id, -1) != row)
            renamed.insert(id);
    }
    if (!renamed.isEmpty() || m_resources_index.size() != m_resources.size())
        rebuildResourceIndex();

    const QSet<QString> new_set(new_resources.keyBegin(), new_resources.keyEnd());

    // see if the kept resources changed in some way
    {
        QSet<QString> kept_set = current_set;
        kept_set.intersect(new_set);

        for (auto const& kept : kept_set) {
            auto row_it = m_resources_index.constFind(kept);
            Q_ASSERT(row_it != m_resources_index.constEnd());
            auto row = row_it.value();

            auto& new_resource = new_resources[kept];
            auto const& current_resource = m_resources.at(row);

            // A rename can preserve mtime, but metadata and pending parses belong to the old path.
            if (!renamed.contains(kept) && new_resource->dateTimeChanged() == current_resource->dateTimeChanged()) {
                // no significant change
                const bool hadIssues = current_resource->hasIssues();
                current_resource->updateIssues(m_instance);

                if (hadIssues != current_resource->hasIssues()) {
                    emit dataChanged(index(row, 0), index(row, columnCount({}) - 1));
                }
                continue;
            }

            // If the resource is resolving, but something about it changed, we don't want to
            // continue the resolving.
            if (current_resource->isResolving()) {
                auto ticket = current_resource->resolutionTicket();
                if (m_active_parse_tasks.contains(ticket)) {
                    auto task = (*m_active_parse_tasks.find(ticket)).get();
                    task->abort();
                }
            }

            m_resources[row].swap(new_resource);
            m_resources.at(row)->updateIssues(m_instance);

            resolveResource(m_resources.at(row));
            emit dataChanged(index(row, 0), index(row, columnCount(QModelIndex()) - 1));
        }
    }

    // remove resources no longer present
    {
        QSet<QString> removed_set = current_set;
        removed_set.subtract(new_set);

        QList<int> removed_rows;
        for (auto& removed : removed_set)
            removed_rows.append(m_resources_index[removed]);

        std::sort(removed_rows.begin(), removed_rows.end(), std::greater<int>());

        for (auto& removed_index : removed_rows) {
            auto removed_it = m_resources.begin() + removed_index;

            Q_ASSERT(removed_it != m_resources.end());

            if ((*removed_it)->isResolving()) {
                auto ticket = (*removed_it)->resolutionTicket();
                if (m_active_parse_tasks.contains(ticket)) {
                    auto task = (*m_active_parse_tasks.find(ticket)).get();
                    task->abort();
                }
            }

            beginRemoveRows(QModelIndex(), removed_index, removed_index);
            m_resources_index.remove((*removed_it)->internal_id());
            m_resources.erase(removed_it);
            for (int row = removed_index; row < m_resources.size(); ++row)
                m_resources_index[m_resources.at(row)->internal_id()] = row;
            endRemoveRows();
        }
    }

    // add new resources to the end
    {
        QSet<QString> added_set = new_set;
        added_set.subtract(current_set);

        // When you have a Qt build with assertions turned on, proceeding here will abort the application
        if (added_set.size() > 0) {
            const int first = static_cast<int>(m_resources.size());
            beginInsertRows(QModelIndex(), first,
                            static_cast<int>(m_resources.size() + added_set.size() - 1));

            for (auto& added : added_set) {
                auto res = new_resources[added];
                res->updateIssues(m_instance);
                m_resources_index[res->internal_id()] = static_cast<int>(m_resources.size());
                m_resources.append(res);
            }

            endInsertRows();
            for (const auto& added : std::as_const(added_set)) {
                const auto res = new_resources.value(added);
                const int row = m_resources_index.value(res->internal_id(), -1);
                if (row >= 0 && row < m_resources.size() && m_resources.at(row).get() == res.get())
                    resolveResource(res);
            }
        }
    }
}
Resource::Ptr ResourceFolderModel::find(QString id)
{
    auto iter =
        std::find_if(m_resources.constBegin(), m_resources.constEnd(), [&](Resource::Ptr const& r) { return r->internal_id() == id; });
    if (iter == m_resources.constEnd())
        return nullptr;
    return *iter;
}
QList<Resource*> ResourceFolderModel::allResources()
{
    QList<Resource*> result;
    result.reserve(m_resources.size());
    for (const Resource ::Ptr& resource : m_resources)
        result.append((resource.get()));
    return result;
}

QList<Resource*> ResourceFolderModel::selectedResources(const QModelIndexList& indexes)
{
    QList<Resource*> result;
    for (const QModelIndex& index : indexes) {
        if (index.column() != 0)
            continue;
        result.append(&at(index.row()));
    }
    return result;
}
