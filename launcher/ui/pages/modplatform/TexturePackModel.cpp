// SPDX-FileCopyrightText: 2023 flowln <flowlnlnln@gmail.com>
//
// SPDX-License-Identifier: GPL-3.0-only

#include "TexturePackModel.h"

#include <utility>
#include <QTimer>

#include "Application.h"

#include "meta/Index.h"
#include "meta/Version.h"

namespace ResourceDownload {
TexturePackResourceModel::TexturePackResourceModel(const BaseInstance& inst,
                                                   ResourceAPI* api,
                                                   const QString& debugName,
                                                   QString metaEntryBase,
                                                   bool useVersionList)
    : ResourcePackResourceModel(inst, api, debugName, std::move(metaEntryBase))
    , m_version_list(APPLICATION->metadataIndex()->get("net.minecraft"))
{
    if (!useVersionList || m_version_list->isLoaded())
        return;
    m_task = m_version_list->getLoadTask();
    if (!m_task || m_task->isFinished())
        return;
    m_waitingForVersions = true;
    auto resume = [this] {
        if (!std::exchange(m_waitingForVersions, false))
            return;
        if (std::exchange(m_searchPending, false))
            search();
    };
    connect(m_task.get(), &Task::finished, this, resume);
    QTimer::singleShot(4000, this, resume);
    if (!m_task->isRunning())
        m_task->start();
}

void TexturePackResourceModel::search()
{
    // Collapse edits into the latest query. Direct project lookup needs no facet.
    m_searchPending = m_waitingForVersions && !m_search_term.startsWith('#');
    if (!m_searchPending)
        ResourceModel::search();
}

std::list<Version> TexturePackResourceModel::texturePackVersions() const
{
    std::list<Version> versions;
    if (!m_version_list->isLoaded()) {
        qWarning() << "Minecraft version list unavailable; showing all entries.";
        return versions;
    }
    // The index does not expose the texturepacks trait. Use the same cutoff
    // for normal searches and direct project links, even after a late load.
    for (const auto& version : m_version_list->versions()) {
        if (auto ver = version->toComparableVersion(); ver <= maximumTexturePackVersion())
            versions.push_back(ver);
    }
    return versions;
}

ResourceAPI::SearchArgs TexturePackResourceModel::createSearchArguments()
{
    auto args = ResourcePackResourceModel::createSearchArguments();
    if (auto versions = texturePackVersions(); !versions.empty())
        args.versions = std::move(versions);
    return args;
}

ResourceAPI::VersionSearchArgs TexturePackResourceModel::createVersionsArguments(const QModelIndex& entry)
{
    auto args = ResourcePackResourceModel::createVersionsArguments(entry);
    args.resourceType = ModPlatform::ResourceType::TexturePack;
    if (auto versions = texturePackVersions(); !versions.empty())
        args.mcVersions = std::move(versions);
    return args;
}

}  // namespace ResourceDownload
