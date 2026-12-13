// SPDX-FileCopyrightText: 2023 flowln <flowlnlnln@gmail.com>
//
// SPDX-License-Identifier: GPL-3.0-only

#include "ModModel.h"

#include "Application.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "minecraft/mod/ModFolderModel.h"
#include "mcmod/McModIndex.h"
#include "modplatform/ModIndex.h"
#include "ui/widgets/ProjectItem.h"

#include <QMessageBox>
#include <algorithm>
#include <list>

namespace ResourceDownload {

namespace {
std::optional<McMod::Match> mcmodMatchForPack(const ModPlatform::IndexedPack& pack)
{
    const auto provider = pack.provider == ModPlatform::ResourceProvider::MODRINTH
                              ? QStringLiteral("modrinth")
                              : pack.provider == ModPlatform::ResourceProvider::FLAME ? QStringLiteral("curseforge") : QString{};
    auto match = McMod::Index::instance().findByProviderId(provider, pack.addonId.toString());
    if (!match && provider == QStringLiteral("curseforge"))
        match = McMod::Index::instance().findByProviderId(provider, pack.slug);
    if (!match)
        match = McMod::Index::instance().find({}, pack.name);
    return match;
}
}  // namespace

ModModel::ModModel(BaseInstance& base_inst, ResourceAPI* api, QString debugName, QString metaEntryBase, bool api_owned)
    : ResourceModel(api, api_owned), m_base_instance(base_inst), m_debugName(debugName + " (Model)"), m_metaEntryBase(metaEntryBase)
{}

QVariant ModModel::data(const QModelIndex& index, int role) const
{
    auto value = ResourceModel::data(index, role);
    if (role != UserDataTypes::TITLE || !APPLICATION->settings()->get("McModSearchEnabled").toBool())
        return value;

    const auto pack = ResourceModel::data(index, Qt::UserRole).value<ModPlatform::IndexedPack::Ptr>();
    if (!pack)
        return value;

    const auto match = mcmodMatchForPack(*pack);
    if (!match || match->project.mainName.trimmed().isEmpty() ||
        pack->name.trimmed().compare(match->project.mainName.trimmed(), Qt::CaseInsensitive) == 0)
        return value;

    return QStringLiteral("%1 · %2").arg(value.toString(), match->project.mainName);
}

/******** Make data requests ********/

ResourceAPI::SearchArgs ModModel::createSearchArguments()
{
    auto profile = static_cast<MinecraftInstance const&>(m_base_instance).getPackProfile();

    Q_ASSERT(profile);
    Q_ASSERT(m_filter);

    std::optional<std::list<Version>> versions{};
    std::optional<QStringList> categories{};
    auto loaders = profile->getSupportedModLoaders();

    // Version filter
    if (!m_filter->versions.empty())
        versions = std::list<Version>(m_filter->versions.begin(), m_filter->versions.end());
    if (m_filter->loaders)
        loaders = m_filter->loaders;
    if (!m_filter->categoryIds.empty())
        categories = m_filter->categoryIds;
    auto side = m_filter->side;

    auto sort = getCurrentSortingMethodByIndex();

    const auto searchTerm = APPLICATION->settings()->get("McModSearchEnabled").toBool()
                                ? McMod::Index::instance().translateSearchTerm(m_search_term)
                                : m_search_term;
    ResourceAPI::SearchArgs args{ ModPlatform::ResourceType::Mod, m_next_search_offset, searchTerm, sort, loaders, versions, side,
                                  categories, m_filter->openSource };
    args.excludeDisclosureTypes = m_filter->excludeDisclosureTypes;
    return args;
}

ResourceAPI::VersionSearchArgs ModModel::createVersionsArguments(const QModelIndex& entry)
{
    auto pack = m_packs[entry.row()];
    auto profile = static_cast<MinecraftInstance const&>(m_base_instance).getPackProfile();

    Q_ASSERT(profile);
    Q_ASSERT(m_filter);

    std::optional<std::list<Version>> versions{};
    auto loaders = profile->getSupportedModLoaders();
    if (!m_filter->versions.empty())
        versions = std::list<Version>(m_filter->versions.begin(), m_filter->versions.end());
    if (m_filter->loaders)
        loaders = m_filter->loaders;

    return { pack, versions, loaders, ModPlatform::ResourceType::Mod };
}

ResourceAPI::ProjectInfoArgs ModModel::createInfoArguments(const QModelIndex& entry)
{
    auto pack = m_packs[entry.row()];
    return { pack };
}

void ModModel::searchWithTerm(const QString& term, unsigned int sort, bool filter_changed)
{
    if (m_search_term == term && m_search_term.isNull() == term.isNull() && m_current_sort_index == sort && !filter_changed) {
        return;
    }

    setSearchTerm(term);
    m_current_sort_index = sort;

    refresh();
}

bool ModModel::isPackInstalled(ModPlatform::IndexedPack::Ptr pack) const
{
    auto allMods = static_cast<MinecraftInstance&>(m_base_instance).loaderModList()->allMods();
    return std::any_of(allMods.cbegin(), allMods.cend(), [pack](Mod* mod) {
        if (auto meta = mod->metadata(); meta)
            return meta->provider == pack->provider && meta->project_id == pack->addonId;
        return false;
    });
}

QVariant ModModel::getInstalledPackVersion(ModPlatform::IndexedPack::Ptr pack) const
{
    auto allMods = static_cast<MinecraftInstance&>(m_base_instance).loaderModList()->allMods();
    for (auto mod : allMods) {
        if (auto meta = mod->metadata(); meta && meta->provider == pack->provider && meta->project_id == pack->addonId) {
            return meta->version();
        }
    }
    return {};
}

bool checkSide(ModPlatform::Side filter, ModPlatform::Side value)
{
    return (filter != ModPlatform::Side::ClientSide && filter != ModPlatform::Side::ServerSide) ||
           (value != ModPlatform::Side::ClientSide && value != ModPlatform::Side::ServerSide) || filter == value;
}

bool ModModel::checkFilters(ModPlatform::IndexedPack::Ptr pack)
{
    if (!m_filter)
        return true;
    return !(m_filter->hideInstalled && isPackInstalled(pack)) && checkSide(m_filter->side, pack->side);
}

bool ModModel::checkVersionFilters(const ModPlatform::IndexedVersion& v)
{
    if (!m_filter)
        return true;
    auto loaders = static_cast<MinecraftInstance&>(m_base_instance).getPackProfile()->getSupportedModLoaders();
    if (m_filter->loaders)
        loaders = m_filter->loaders;
    return (!optedOut(v) &&                                                         // is opted out(aka curseforge download link)
            (!loaders.has_value() || !v.loaders || loaders.value() & v.loaders) &&  // loaders
            checkSide(m_filter->side, v.side) &&                                    // side
            (m_filter->releases.empty() ||                                          // releases
             std::find(m_filter->releases.cbegin(), m_filter->releases.cend(), v.version_type) != m_filter->releases.cend()) &&
            m_filter->checkMcVersions(v.mcVersion));  // mcVersions
}

}  // namespace ResourceDownload
