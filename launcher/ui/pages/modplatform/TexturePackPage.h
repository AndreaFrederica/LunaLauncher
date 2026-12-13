// SPDX-FileCopyrightText: 2023 flowln <flowlnlnln@gmail.com>
//
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "ui/dialogs/ResourceDownloadDialog.h"
#include "ui/pages/modplatform/ResourcePackPage.h"
#include "ui/pages/modplatform/TexturePackModel.h"
#include "ui_ResourcePage.h"

namespace Ui {
class ResourcePage;
}

namespace ResourceDownload {

class TexturePackDownloadDialog;

class TexturePackResourcePage : public ResourcePackResourcePage {
    Q_OBJECT

   public:
    template <typename T>
    static T* create(TexturePackDownloadDialog* dialog, BaseInstance& instance)
    {
        auto page = new T(dialog, instance);
        auto model = page->getModel();
        page->m_ui->packView->setModel(model);
        page->addSortings();
        page->m_ui->packDescription->setMetaEntry(page->metaEntryBase());

        connect(model, &ResourceModel::versionListUpdated, page, &ResourcePage::versionListUpdated);
        connect(model, &ResourceModel::projectInfoUpdated, page, &ResourcePage::updateUi);
        connect(model, &QAbstractListModel::modelReset, page, &ResourcePage::modelReset);
        connect(page->m_ui->sortByBox, &QComboBox::currentIndexChanged, page, &TexturePackResourcePage::triggerSearch);
        connect(page->m_ui->packView->selectionModel(), &QItemSelectionModel::currentChanged, page,
                &TexturePackResourcePage::onSelectionChanged);
        connect(page->m_ui->versionSelectionBox, &QComboBox::currentIndexChanged, page, &TexturePackResourcePage::onVersionSelectionChanged);
        connect(page->m_ui->resourceSelectionButton, &QPushButton::clicked, page, &TexturePackResourcePage::onResourceSelected);

        return page;
    }

    //: The plural version of 'texture pack'
    inline QString resourcesString() const override { return tr("texture packs"); }
    //: The singular version of 'texture packs'
    inline QString resourceString() const override { return tr("texture pack"); }

   protected:
    TexturePackResourcePage(TexturePackDownloadDialog* dialog, BaseInstance& instance) : ResourcePackResourcePage(dialog, instance) {}
};

}  // namespace ResourceDownload
