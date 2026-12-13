#pragma once

#include "ResourceFolderModel.h"

#include "ResourcePack.h"

class ResourcePackFolderModel : public ResourceFolderModel {
    Q_OBJECT
   public:
    bool supportsImage() const override { return true; }
    enum Columns { ActiveColumn = 0, NameColumn, PackFormatColumn, DateColumn, ProviderColumn, SizeColumn, VersionColumn, FileNameColumn, NUM_COLUMNS };

    explicit ResourcePackFolderModel(const QDir& dir, BaseInstance* instance, bool is_indexed, bool create_dir, QObject* parent = nullptr);

    QString id() const override { return "resourcepacks"; }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    int columnCount(const QModelIndex& parent) const override;

    [[nodiscard]] ResourceFactory resourceFactory() const override { return &makeResource<ResourcePack>; }
    [[nodiscard]] Task* createParseTask(Resource&) override;

    RESOURCE_HELPERS(ResourcePack)

   private:
    void onParseSucceeded(int ticket, QString resourceId) override;
};
