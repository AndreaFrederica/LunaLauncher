#include "FlameModel.h"
#include <Json.h>
#include "Application.h"
#include "modplatform/ModIndex.h"
#include "modplatform/ResourceAPI.h"
#include "modplatform/flame/FlameAPI.h"
#include "ui/widgets/ProjectItem.h"

#include "net/ApiRequest.h"

#include <Version.h>

#include <QPointer>
#include <QtMath>
#include <list>
#include <memory>
#include <utility>

namespace Flame {

ListModel::ListModel(QObject* parent) : QAbstractListModel(parent) {}

ListModel::~ListModel() {}

int ListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_modpacks.size();
}

int ListModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : 1;
}

QVariant ListModel::data(const QModelIndex& index, int role) const
{
    int pos = index.row();
    if (pos >= m_modpacks.size() || pos < 0 || !index.isValid()) {
        return QString("INVALID INDEX %1").arg(pos);
    }

    auto pack = m_modpacks.at(pos);
    switch (role) {
        case Qt::ToolTipRole: {
            if (pack->description.length() > 100) {
                // some magic to prevent to long tooltips and replace html linebreaks
                QString edit = pack->description.left(97);
                edit = edit.left(edit.lastIndexOf("<br>")).left(edit.lastIndexOf(" ")).append("...");
                return edit;
            }
            return pack->description;
        }
        case Qt::DecorationRole: {
            if (m_logoMap.contains(pack->logoName)) {
                return (m_logoMap.value(pack->logoName));
            }
            QIcon icon = QIcon::fromTheme("screenshot-placeholder");
            ((ListModel*)this)->requestLogo(pack->logoName, pack->logoUrl);
            return icon;
        }
        case Qt::UserRole: {
            QVariant v;
            v.setValue(pack);
            return v;
        }
        case Qt::SizeHintRole:
            return QSize(0, 58);
        case UserDataTypes::TITLE:
            return pack->name;
        case UserDataTypes::DESCRIPTION:
            return pack->description;
        case UserDataTypes::INSTALLED:
            return false;
        default:
            break;
    }
    return QVariant();
}

bool ListModel::setData(const QModelIndex& index, const QVariant& value, [[maybe_unused]] int role)
{
    int pos = index.row();
    if (pos >= m_modpacks.size() || pos < 0 || !index.isValid())
        return false;

    m_modpacks[pos] = value.value<ModPlatform::IndexedPack::Ptr>();

    return true;
}

void ListModel::logoLoaded(QString logo, QIcon out)
{
    m_loadingLogos.removeAll(logo);
    m_logoMap.insert(logo, out);
    for (int i = 0; i < m_modpacks.size(); i++) {
        if (m_modpacks[i]->logoName == logo) {
            emit dataChanged(createIndex(i, 0), createIndex(i, 0), { Qt::DecorationRole });
        }
    }
}

void ListModel::logoFailed(QString logo)
{
    m_failedLogos.append(logo);
    m_loadingLogos.removeAll(logo);
}

void ListModel::requestLogo(QString logo, QString url)
{
    if (m_loadingLogos.contains(logo) || m_failedLogos.contains(logo)) {
        return;
    }

    MetaEntryPtr entry = APPLICATION->metacache()->resolveEntry("FlamePacks", QString("logos/%1").arg(logo));
    auto job = new NetJob(QString("Flame Icon Download %1").arg(logo), APPLICATION->network());
    job->setAskRetry(false);
    job->addNetAction(Net::ApiRequest::makeCached(QUrl(url), entry));

    auto fullPath = entry->getFullPath();
    connect(job, &Task::finished, job, &QObject::deleteLater);
    connect(job, &NetJob::succeeded, this, [this, logo, fullPath] {
        emit logoLoaded(logo, QIcon(fullPath));
        if (auto callback = m_waitingCallbacks.take(logo))
            callback(fullPath);
    });

    connect(job, &NetJob::failed, this, [this, logo] {
        m_waitingCallbacks.remove(logo);
        emit logoFailed(logo);
    });

    connect(job, &Task::aborted, this, [this, logo] {
        m_waitingCallbacks.remove(logo);
        m_loadingLogos.removeAll(logo);
    });
    m_loadingLogos.append(logo);
    job->start();
}

void ListModel::getLogo(const QString& logo, const QString& logoUrl, LogoCallback callback)
{
    if (m_logoMap.contains(logo)) {
        callback(APPLICATION->metacache()->resolveEntry("FlamePacks", QString("logos/%1").arg(logo))->getFullPath());
    } else if (!m_failedLogos.contains(logo)) {
        m_waitingCallbacks.insert(logo, std::move(callback));
        requestLogo(logo, logoUrl);
    }
}

Qt::ItemFlags ListModel::flags(const QModelIndex& index) const
{
    return QAbstractListModel::flags(index);
}

bool ListModel::canFetchMore(const QModelIndex& parent) const
{
    return !parent.isValid() && m_searchState == CanPossiblyFetchMore && !hasActiveSearchJob();
}

void ListModel::fetchMore(const QModelIndex& parent)
{
    if (!canFetchMore(parent))
        return;
    if (m_nextSearchOffset == 0) {
        qWarning() << "fetchMore with 0 offset is wrong...";
        return;
    }
    performPaginatedSearch();
}

void ListModel::performPaginatedSearch()
{
    static const FlameAPI api;
    m_searchState = None;
    const auto current = [model = QPointer<ListModel>(this), generation = ++m_searchGeneration] {
        return model && model->m_searchGeneration == generation;
    };
    if (m_currentSearchTerm.startsWith('#') && m_currentSearchTerm.size() > 1) {
        // Only fetch the project here. getProjectInfo would synchronously fetch its body too.
        const auto id = m_currentSearchTerm.mid(1).trimmed();
        bool valid = false;
        const int projectId = id.toInt(&valid);
        if (!valid || projectId <= 0) {
            searchRequestFailed(tr("Invalid CurseForge project ID"));
            return;
        }
        auto [job, response] = api.getProject(QString::number(projectId));
        if (!job) {
            searchRequestFailed(tr("Could not request CurseForge project"));
            return;
        }
        connect(job.get(), &Task::succeeded, this, [this, current, response, projectId] {
            if (!current())
                return;
            try {
                auto root = Json::requireObject(QJsonDocument::fromJson(*response));
                auto data = Json::requireObject(root, "data");
                auto pack = std::make_shared<ModPlatform::IndexedPack>();
                FlameMod::loadIndexedPack(*pack, data);
                if (pack->addonId.toInt() != projectId) {
                    searchRequestFailed(tr("Unexpected CurseForge project ID"));
                    return;
                }
                searchRequestFinished({ pack });
            } catch (const JSONValidationError& e) {
                searchRequestFailed(e.cause());
            }
        });
        connect(job.get(), &Task::failed, this, [this, current](const QString& reason) {
            if (current())
                searchRequestFailed(reason);
        });
        connect(job.get(), &Task::aborted, this, [this, current] {
            if (current())
                searchRequestFailed("Aborted");
        });
        m_jobPtr = job;
        job->start();
        return;
    }
    ResourceAPI::SortingMethod sort{};
    sort.index = m_currentSort + 1;

    ResourceAPI::Callback<QList<ModPlatform::IndexedPack::Ptr>> callbacks{};

    callbacks.on_succeed = [this, current](auto& doc) {
        if (current())
            searchRequestFinished(doc);
    };
    callbacks.on_fail = [this, current](const QString& reason, int) {
        if (current())
            searchRequestFailed(reason);
    };
    callbacks.on_abort = [this, current] {
        if (current())
            searchRequestFailed("Aborted");
    };

    std::optional<std::list<Version>> versions = std::nullopt;
    if (!m_filter->versions.empty()) {
        versions = std::list<Version>(m_filter->versions.begin(), m_filter->versions.end());
    }

    auto netJob = api.searchProjects({ ModPlatform::ResourceType::Modpack, m_nextSearchOffset, m_currentSearchTerm, sort, m_filter->loaders,
                                       versions, ModPlatform::Side::NoSide, m_filter->categoryIds, m_filter->openSource },
                                     std::move(callbacks));

    m_jobPtr = netJob;
    if (netJob)
        netJob->start();
}

void ListModel::searchWithTerm(const QString& term, int sort, std::shared_ptr<ModFilterWidget::Filter> filter, bool filterChanged)
{
    if (m_filter && m_currentSearchTerm == term && m_currentSearchTerm.isNull() == term.isNull() && m_currentSort == sort && !filterChanged) {
        return;
    }
    m_currentSearchTerm = term;
    m_currentSort = sort;
    m_filter = filter;
    ++m_searchGeneration;
    if (hasActiveSearchJob())
        m_jobPtr->abort();
    m_jobPtr.reset();
    m_waitingCallbacks.clear();
    m_searchState = None;
    beginResetModel();
    m_modpacks.clear();
    endResetModel();

    m_nextSearchOffset = 0;
    performPaginatedSearch();
}

void Flame::ListModel::searchRequestFinished(const QList<ModPlatform::IndexedPack::Ptr>& newList)
{
    m_jobPtr.reset();

    if (newList.size() < 25) {
        m_searchState = Finished;
    } else {
        m_nextSearchOffset += 25;
        m_searchState = CanPossiblyFetchMore;
    }

    // When you have a Qt build with assertions turned on, proceeding here will abort the application
    if (newList.size() == 0)
        return;

    beginInsertRows(QModelIndex(), m_modpacks.size(), m_modpacks.size() + newList.size() - 1);
    m_modpacks.append(newList);
    endInsertRows();
}

void Flame::ListModel::searchRequestFailed(const QString& reason)
{
    qWarning() << "CurseForge modpack search failed:" << reason;
    m_jobPtr.reset();
    m_searchState = Finished;
}

}  // namespace Flame
