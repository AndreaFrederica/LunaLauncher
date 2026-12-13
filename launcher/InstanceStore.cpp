// SPDX-License-Identifier: GPL-3.0-only

#include "InstanceStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <utility>

namespace {

bool hasPrismInstances(const QDir& dir)
{
    if (QFileInfo(dir, QStringLiteral("instgroups.json")).isFile())
        return true;
    QDirIterator children(dir.absolutePath(), QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
    while (children.hasNext()) {
        if (QFileInfo(QDir(children.next()), QStringLiteral("instance.cfg")).isFile())
            return true;
    }
    return false;
}

QString configIn(const QDir& root)
{
    for (const auto* name : { "prismlauncher.cfg", "multimc.cfg", "polymc.cfg" }) {
        const QFileInfo file(root, name);
        if (file.isFile() && !file.isSymLink() && file.size() <= 4 * 1024 * 1024)
            return file.absoluteFilePath();
    }
    return {};
}

QString layoutPath(const QDir& root, const QString& value)
{
    const auto path = QDir::fromNativeSeparators(value.trimmed());
    if (path.isEmpty() || path.contains(QChar::Null) || path.startsWith(":") || path.startsWith("//"))
        return {};
    const auto absolute = QDir::cleanPath(root.absoluteFilePath(path));
    const QFileInfo file(absolute);
    if (QDir(absolute).isRoot() || file.isSymLink() || file.isJunction() ||
        (file.exists() && (!file.isDir() || file.canonicalFilePath() != absolute)))
        return {};
    return absolute;
}

bool resolveStore(InstanceStore& store, bool restoring = false)
{
    store.path = InstanceStoreRegistry::normalizePath(store.path);
    auto dataRoot = store.context.dataRoot;
    store.context = {};
    if (store.path.isEmpty())
        return false;
    if (!store.isPrism() || store.origin != InstanceStoreOrigin::User)
        return true;

    const QDir selected(store.path);
    auto& context = store.context;
    context.instancesRoot = store.path;
    bool discoverInstances = false;
    if (!dataRoot.isEmpty()) {
        // An explicit or persisted association pins the selected store. Never
        // follow a subsequent InstanceDir change to a different writable tree.
        if (!QDir::isAbsolutePath(dataRoot) || QDir(dataRoot).isRoot() || (!restoring && !QFileInfo(dataRoot).isDir()))
            return false;
        dataRoot = InstanceStoreRegistry::normalizePath(dataRoot);
        if (dataRoot == store.path || QDir(dataRoot).isRoot())
            return false;
    } else if (selected.dirName().compare("instances", Qt::CaseInsensitive) == 0) {
        dataRoot = QFileInfo(store.path).absolutePath();
    } else {
        const QDir child(selected.filePath("instances"));
        if (QFileInfo(selected, "instance.cfg").isFile() ||
            (configIn(selected).isEmpty() && (!child.exists() || !hasPrismInstances(child))) || hasPrismInstances(selected))
            return true;
        dataRoot = store.path;
        discoverInstances = true;
    }
    const QDir root(dataRoot);
    if (root.isRoot())
        return !discoverInstances;
    context.dataRoot = dataRoot;
    context.configPath = configIn(root);
    QString instances = "instances", icons = "icons", java = "java";
    if (!context.configPath.isEmpty()) {
        QSettings settings(context.configPath, QSettings::IniFormat);
        settings.setFallbacksEnabled(false);
        if (discoverInstances)
            instances = settings.value("InstanceDir", instances).toString();
        icons = settings.value("IconsDir", icons).toString();
        java = settings.value("JavaDir", java).toString();
        if (discoverInstances && settings.status() != QSettings::NoError)
            return false;
    }
    if (discoverInstances) {
        const auto target = layoutPath(root, instances);
        const auto relative = QDir(target).relativeFilePath(dataRoot);
        if (target.isEmpty() || !QFileInfo(target).isDir() || (!relative.startsWith("../") && !QDir::isAbsolutePath(relative)))
            return false;
        context.instancesRoot = store.path = target;
    }
    context.iconsRoot = layoutPath(root, icons);
    // Reserved for possible Java discovery. Mounting a store does not scan or select external runtimes.
    context.javaRoot = layoutPath(root, java);
    context.librariesRoot = root.filePath("libraries");
    context.assetsRoot = root.filePath("assets");
    // Informational only. Reusing the small external meta cache offers little benefit and risks
    // conflicting launch definitions. Luna resolves components through its own metadata provider.
    context.metadataRoot = root.filePath("meta");
    return true;
}

QString formatToString(InstanceStoreFormat format)
{
    return format == InstanceStoreFormat::VanillaCompatible ? QStringLiteral("vanilla-compatible") : QStringLiteral("prism");
}

InstanceStoreFormat formatFromString(const QString& value)
{
    return value.compare(QStringLiteral("vanilla-compatible"), Qt::CaseInsensitive) == 0 ? InstanceStoreFormat::VanillaCompatible
                                                                                          : InstanceStoreFormat::Prism;
}

QString originToString(InstanceStoreOrigin origin)
{
    return origin == InstanceStoreOrigin::PortableDerived ? QStringLiteral("portable-derived") : QStringLiteral("user");
}

InstanceStoreOrigin originFromString(const QString& value)
{
    return value.compare(QStringLiteral("portable-derived"), Qt::CaseInsensitive) == 0 ? InstanceStoreOrigin::PortableDerived
                                                                                         : InstanceStoreOrigin::User;
}

QJsonObject storeToJson(const InstanceStore& store)
{
    return QJsonObject{
        { "id", store.id },
        { "name", store.name },
        { "path", store.path },
        { "dataRoot", store.context.dataRoot },
        { "exists", QFileInfo(store.path).isDir() },
        { "format", formatToString(store.format) },
        { "origin", originToString(store.origin) },
        { "enabled", store.enabled },
        { "writable", store.writable },
        { "defaultForNewInstances", store.defaultForNewInstances },
        { "autoEnableWhenPortable", store.autoEnableWhenPortable },
    };
}

InstanceStore storeFromJson(const QJsonObject& object)
{
    InstanceStore store;
    store.id = object.value("id").toString();
    store.name = object.value("name").toString();
    store.path = object.value("path").toString();
    store.context.dataRoot = object.value("dataRoot").toString();
    store.format = formatFromString(object.value("format").toString());
    store.origin = originFromString(object.value("origin").toString());
    store.enabled = object.value("enabled").toBool(true);
    store.writable = object.value("writable").toBool(store.isPrism());
    store.defaultForNewInstances = object.value("defaultForNewInstances").toBool(false);
    store.autoEnableWhenPortable = object.value("autoEnableWhenPortable").toBool(false);
    return store;
}

void setError(QString* error, const QString& message)
{
    if (error)
        *error = message;
}

}  // namespace

InstanceStoreRegistry InstanceStoreRegistry::fromJson(const QJsonDocument& document, QString* error)
{
    InstanceStoreRegistry registry;
    if (document.isNull() || !document.isObject()) {
        setError(error, QStringLiteral("Instance store registry must be a JSON object."));
        return registry;
    }

    const auto root = document.object();
    const auto version = root.value("formatVersion").toInt(CurrentFormatVersion);
    if (version != CurrentFormatVersion) {
        setError(error, QStringLiteral("Unsupported instance store registry format version %1.").arg(version));
        return registry;
    }

    const auto stores = root.value("stores").toArray(root.value("InstanceStores").toArray());
    for (const auto& value : stores) {
        if (!value.isObject())
            continue;
        registry.m_stores.append(storeFromJson(value.toObject()));
    }
    return registry;
}

InstanceStoreRegistry InstanceStoreRegistry::load(const QString& filePath, QString* error)
{
    QFile file(filePath);
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("Could not open instance store registry: %1").arg(file.errorString()));
        return {};
    }

    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        setError(error, QStringLiteral("Could not parse instance store registry: %1").arg(parseError.errorString()));
        return {};
    }
    return fromJson(document, error);
}

bool InstanceStoreRegistry::save(const QString& filePath, QString* error) const
{
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        setError(error, QStringLiteral("Could not write instance store registry: %1").arg(file.errorString()));
        return false;
    }

    const auto data = toJson().toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size() || !file.commit()) {
        setError(error, QStringLiteral("Could not commit instance store registry: %1").arg(file.errorString()));
        return false;
    }
    return true;
}

QJsonDocument InstanceStoreRegistry::toJson() const
{
    QJsonArray stores;
    for (const auto& store : m_stores)
        stores.append(storeToJson(store));

    return QJsonDocument(QJsonObject{ { "formatVersion", CurrentFormatVersion }, { "InstanceStores", stores } });
}

void InstanceStoreRegistry::normalize(const QString& launcherRoot, bool portable)
{
    QList<InstanceStore> normalized;
    QHash<QString, qsizetype> byPath;

    auto mergeStore = [&normalized, &byPath](InstanceStore store) {
        if (!resolveStore(store, true))
            return;
        store.canonicalPath = store.path;
        if (store.id.isEmpty())
            store.id = makeId(store.canonicalPath);
        if (store.name.isEmpty())
            store.name = QFileInfo(store.path).fileName();
        if (store.name.isEmpty())
            store.name = store.id;

        const auto existing = byPath.find(store.canonicalPath);
        if (existing == byPath.end()) {
            byPath.insert(store.canonicalPath, normalized.size());
            normalized.append(std::move(store));
            return;
        }

        auto& previous = normalized[*existing];
        previous.enabled = previous.enabled || store.enabled;
        // Duplicate paths cannot grant write access to a read-only Prism mount.
        if (!previous.isPrism())
            previous.writable = previous.writable || store.writable;
        else if (previous.context.dataRoot.isEmpty() && store.isPrism())
            previous.context = store.context;
        previous.defaultForNewInstances = previous.defaultForNewInstances || store.defaultForNewInstances;
        previous.autoEnableWhenPortable = previous.autoEnableWhenPortable || store.autoEnableWhenPortable;
        if (previous.name.isEmpty() && !store.name.isEmpty())
            previous.name = store.name;
    };

    const auto currentPortablePath = launcherRoot.isEmpty() ? QString{} : normalizePath(portableInstancesPath(launcherRoot));
    for (const auto& store : m_stores) {
        // Derived candidates belong to this executable, not to a shared data
        // directory or to a copied portable profile. Explicit user stores stay.
        if (!launcherRoot.isEmpty() && store.origin == InstanceStoreOrigin::PortableDerived
            && (!portable || normalizePath(store.path) != currentPortablePath))
            continue;
        mergeStore(store);
    }

    if (portable && !launcherRoot.isEmpty()) {
        const auto portablePath = portableInstancesPath(launcherRoot);
        // The portable UserData store is part of the launcher layout. Create
        // it while portable mode is active so the registry never exposes a
        // default store that cannot be scanned immediately after startup.
        if (portable)
            QDir().mkpath(portablePath);

        bool found = false;
        for (auto& store : normalized) {
            if (store.canonicalPath == normalizePath(portablePath)) {
                found = true;
                // Older registries did not tag this reserved path as a
                // portable-derived store. Upgrade it in place so a previous
                // `enabled: false` value cannot permanently disable the
                // automatically managed UserData/instances directory.
                if (store.origin == InstanceStoreOrigin::User) {
                    store.id = QStringLiteral("portable-userdata");
                    store.name = QStringLiteral("便携版实例目录");
                    store.format = InstanceStoreFormat::Prism;
                    store.origin = InstanceStoreOrigin::PortableDerived;
                    store.context = {};
                    store.writable = true;
                    store.autoEnableWhenPortable = true;
                }
                // A derived portable store follows the selected mode while
                // autoEnableWhenPortable remains available for an explicit
                // user disable in the settings UI.
                if (store.origin == InstanceStoreOrigin::PortableDerived) {
                    if (portable && store.autoEnableWhenPortable) {
                        store.enabled = true;
                        store.defaultForNewInstances = true;
                    } else if (!portable) {
                        store.enabled = false;
                        store.defaultForNewInstances = false;
                    }
                }
                break;
            }
        }
        if (!found) {
            InstanceStore candidate;
            candidate.id = QStringLiteral("portable-userdata");
            candidate.name = QStringLiteral("便携版实例目录");
            candidate.path = portablePath;
            candidate.format = InstanceStoreFormat::Prism;
            candidate.origin = InstanceStoreOrigin::PortableDerived;
            candidate.enabled = portable;
            candidate.writable = true;
            candidate.defaultForNewInstances = portable;
            candidate.autoEnableWhenPortable = true;
            mergeStore(std::move(candidate));
        }
    }

    bool hasDefault = false;
    for (auto& store : normalized) {
        if (store.defaultForNewInstances && store.enabled && store.writable) {
            hasDefault = true;
            break;
        }
    }
    if (!hasDefault) {
        for (auto& store : normalized) {
            if (store.enabled && store.writable && store.isPrism()) {
                store.defaultForNewInstances = true;
                hasDefault = true;
                break;
            }
        }
    }

    m_stores = std::move(normalized);
}

bool InstanceStoreRegistry::addOrUpdate(InstanceStore store)
{
    if (!resolveStore(store))
        return false;
    store.canonicalPath = store.path;
    const bool explicitId = !store.id.isEmpty();
    if (!explicitId)
        store.id = makeId(store.canonicalPath);
    for (const auto& existing : std::as_const(m_stores)) {
        if (existing.canonicalPath == store.canonicalPath && existing.isPrism() && !existing.writable &&
            !(explicitId && store.id == existing.id)) {
            store.writable = false;
            store.defaultForNewInstances = false;
        }
    }
    if (store.defaultForNewInstances) {
        for (auto& existing : m_stores)
            existing.defaultForNewInstances = false;
    }
    for (auto& existing : m_stores) {
        if (existing.id == store.id && (explicitId || existing.canonicalPath != store.canonicalPath)) {
            existing = std::move(store);
            return true;
        }
        if (existing.canonicalPath == store.canonicalPath) {
            // A path alias must not replace the stable identity already
            // registered for this store. Merge user-visible capability flags
            // while retaining the first registration's id and name.
            if (existing.context.dataRoot.isEmpty() && existing.isPrism())
                existing.context = store.context;
            existing.enabled = existing.enabled || store.enabled;
            existing.writable = existing.writable || store.writable;
            existing.defaultForNewInstances = existing.defaultForNewInstances || store.defaultForNewInstances;
            existing.autoEnableWhenPortable = existing.autoEnableWhenPortable || store.autoEnableWhenPortable;
            if (existing.name.isEmpty())
                existing.name = store.name;
            return true;
        }
    }
    m_stores.append(std::move(store));
    return true;
}

LauncherDataContext InstanceStoreRegistry::contextForInstance(const QString& instanceRoot) const
{
    const QFileInfo instance(instanceRoot);
    if (!instance.isDir() || instance.isSymLink() || instance.isJunction())
        return {};
    const auto parent = instance.absoluteDir().canonicalPath();
    for (const auto& store : m_stores) {
        if (store.enabled && store.isPrism() && !parent.isEmpty() && store.canonicalPath == parent)
            return store.context;
    }
    return {};
}

bool InstanceStoreRegistry::remove(const QString& id)
{
    for (auto it = m_stores.begin(); it != m_stores.end(); ++it) {
        if (it->id == id) {
            m_stores.erase(it);
            return true;
        }
    }
    return false;
}

InstanceStore* InstanceStoreRegistry::find(const QString& id)
{
    for (auto& store : m_stores) {
        if (store.id == id)
            return &store;
    }
    return nullptr;
}

const InstanceStore* InstanceStoreRegistry::find(const QString& id) const
{
    for (const auto& store : m_stores) {
        if (store.id == id)
            return &store;
    }
    return nullptr;
}

InstanceStore* InstanceStoreRegistry::defaultStore()
{
    for (auto& store : m_stores) {
        if (store.isPrism() && store.defaultForNewInstances && store.enabled && store.writable)
            return &store;
    }
    for (auto& store : m_stores) {
        if (store.enabled && store.writable && store.isPrism())
            return &store;
    }
    return nullptr;
}

const InstanceStore* InstanceStoreRegistry::defaultStore() const
{
    return const_cast<InstanceStoreRegistry*>(this)->defaultStore();
}

QString InstanceStoreRegistry::portableInstancesPath(const QString& launcherRoot)
{
    return QDir::cleanPath(QDir(launcherRoot).filePath(QStringLiteral("UserData/instances")));
}

QString InstanceStoreRegistry::normalizePath(const QString& path)
{
    if (path.trimmed().isEmpty())
        return {};

    const QFileInfo info(path);
    const auto canonical = info.exists() ? info.canonicalFilePath() : info.absoluteFilePath();
    return QDir::cleanPath(canonical);
}

QString InstanceStoreRegistry::makeId(const QString& canonicalPath)
{
    const auto digest = QCryptographicHash::hash(canonicalPath.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("store-%1").arg(QString::fromLatin1(digest));
}

