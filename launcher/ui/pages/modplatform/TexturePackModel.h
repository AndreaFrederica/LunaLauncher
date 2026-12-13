// SPDX-FileCopyrightText: 2023 flowln <flowlnlnln@gmail.com>
//
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <list>

#include "meta/VersionList.h"
#include "ui/pages/modplatform/ResourcePackModel.h"

namespace ResourceDownload {

class TexturePackResourceModel : public ResourcePackResourceModel {
    Q_OBJECT

   public:
    TexturePackResourceModel(const BaseInstance& inst, ResourceAPI* api, const QString& debugName, QString metaEntryBase,
                             bool useVersionList = true);

    inline ::Version maximumTexturePackVersion() const { return { "1.6" }; }

    void search() override;
    ResourceAPI::SearchArgs createSearchArguments() override;
    ResourceAPI::VersionSearchArgs createVersionsArguments(const QModelIndex&) override;

   private:
    std::list<Version> texturePackVersions() const;
    Meta::VersionList::Ptr m_version_list;
    Task::Ptr m_task;
    bool m_waitingForVersions = false;
    bool m_searchPending = false;
};

}  // namespace ResourceDownload
