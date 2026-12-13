// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QJsonDocument>
#include <QList>
#include <QString>

enum class InstanceStoreFormat {
    Prism,
    VanillaCompatible,
};

enum class InstanceStoreOrigin {
    User,
    PortableDerived,
};

// Snapshot of a mounted launcher layout, not imported launcher settings.
struct LauncherDataContext {
    QString dataRoot;
    QString configPath;
    QString instancesRoot;
    QString iconsRoot;
    QString javaRoot;
    QString librariesRoot;
    QString assetsRoot;
    QString metadataRoot;
};

struct InstanceStore {
    QString id;
    QString name;
    QString path;
    QString canonicalPath;
    InstanceStoreFormat format = InstanceStoreFormat::Prism;
    InstanceStoreOrigin origin = InstanceStoreOrigin::User;
    bool enabled = true;
    bool writable = true;
    bool defaultForNewInstances = false;
    bool autoEnableWhenPortable = false;

    LauncherDataContext context;

    bool isPrism() const { return format == InstanceStoreFormat::Prism; }
    bool isVanillaCompatible() const { return format == InstanceStoreFormat::VanillaCompatible; }
};

class InstanceStoreRegistry {
   public:
    static constexpr int CurrentFormatVersion = 1;

    static InstanceStoreRegistry fromJson(const QJsonDocument& document, QString* error = nullptr);
    static InstanceStoreRegistry load(const QString& filePath, QString* error = nullptr);

    bool save(const QString& filePath, QString* error = nullptr) const;
    QJsonDocument toJson() const;

    void normalize(const QString& launcherRoot, bool portable);

    const QList<InstanceStore>& stores() const { return m_stores; }
    QList<InstanceStore>& stores() { return m_stores; }

    bool addOrUpdate(InstanceStore store);
    LauncherDataContext contextForInstance(const QString& instanceRoot) const;
    bool remove(const QString& id);
    InstanceStore* find(const QString& id);
    const InstanceStore* find(const QString& id) const;
    InstanceStore* defaultStore();
    const InstanceStore* defaultStore() const;

    static QString portableInstancesPath(const QString& launcherRoot);
    static QString normalizePath(const QString& path);
    static QString makeId(const QString& canonicalPath);

   private:
    QList<InstanceStore> m_stores;
};

