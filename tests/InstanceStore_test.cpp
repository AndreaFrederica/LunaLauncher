#include "InstanceStore.h"
#include "minecraft/update/ExternalPrismCache.h"
#include <QScopeGuard>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class InstanceStoreTest : public QObject {
    Q_OBJECT

   private slots:
    void normalizesPortableCandidateWithoutEnablingInUserMode();
    void enablesPortableCandidateInPortableMode();
    void upgradesLegacyPortableStoreAndCreatesDirectory();
    void deduplicatesStoresByCanonicalPath();
    void recognizesExternalPrismRoot();
    void resolvesCustomLayout();
    void verifiesExternalCacheCopies();
    void keepsExplicitStoreLayouts();
    void roundTripsRegistry();
    void discardsForeignDerivedStoresButKeepsExplicitStores();
};

void InstanceStoreTest::normalizesPortableCandidateWithoutEnablingInUserMode()
{
    QTemporaryDir launcher;
    QVERIFY(launcher.isValid());

    InstanceStoreRegistry registry;
    registry.normalize(launcher.path(), false);

    QVERIFY(registry.stores().isEmpty());
}

void InstanceStoreTest::enablesPortableCandidateInPortableMode()
{
    QTemporaryDir launcher;
    QVERIFY(launcher.isValid());

    InstanceStoreRegistry registry;
    registry.normalize(launcher.path(), true);

    QCOMPARE(registry.stores().size(), 1);
    const auto& store = registry.stores().constFirst();
    QVERIFY(store.enabled);
    QVERIFY(store.defaultForNewInstances);
}

void InstanceStoreTest::upgradesLegacyPortableStoreAndCreatesDirectory()
{
    QTemporaryDir launcher;
    QVERIFY(launcher.isValid());

    // This is the shape written by early installer-shell builds: a plain
    // Prism entry at the reserved UserData/instances path with no portable
    // metadata and with the old disabled default.
    InstanceStore legacy;
    legacy.path = InstanceStoreRegistry::portableInstancesPath(launcher.path());
    legacy.format = InstanceStoreFormat::Prism;
    legacy.origin = InstanceStoreOrigin::User;
    legacy.enabled = false;
    legacy.writable = true;

    InstanceStoreRegistry registry;
    registry.addOrUpdate(legacy);
    QVERIFY(!QDir(legacy.path).exists());
    registry.normalize(launcher.path(), true);

    QCOMPARE(registry.stores().size(), 1);
    const auto& store = registry.stores().constFirst();
    QCOMPARE(store.id, QStringLiteral("portable-userdata"));
    QCOMPARE(store.origin, InstanceStoreOrigin::PortableDerived);
    QVERIFY(store.enabled);
    QVERIFY(store.defaultForNewInstances);
    QVERIFY(store.autoEnableWhenPortable);
    QVERIFY(QDir(store.path).exists());
}

void InstanceStoreTest::deduplicatesStoresByCanonicalPath()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());

    InstanceStore first;
    first.id = QStringLiteral("first");
    first.name = QStringLiteral("First");
    first.path = root.path();
    first.enabled = true;

    InstanceStore second;
    second.id = QStringLiteral("second");
    second.name = QStringLiteral("Second");
    second.path = QDir(root.path()).filePath(QStringLiteral("."));
    second.enabled = false;

    InstanceStoreRegistry registry;
    registry.addOrUpdate(first);
    registry.addOrUpdate(second);
    registry.normalize({}, false);

    QCOMPARE(registry.stores().size(), 1);
    QCOMPARE(registry.stores().constFirst().id, QStringLiteral("first"));
    QVERIFY(registry.stores().constFirst().enabled);
}

void InstanceStoreTest::recognizesExternalPrismRoot()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    QVERIFY(root.mkpath("instances"));
    const auto instances = QDir(root.filePath("instances")).canonicalPath();
    InstanceStore store;
    store.path = root.path();
    store.name = "External";
    InstanceStoreRegistry registry;
    registry.addOrUpdate(store);
    // The directory name alone is not evidence of a launcher data root.
    QCOMPARE(registry.stores().constFirst().path, root.canonicalPath());
    const auto oldId = registry.stores().constFirst().id;
    const auto saved = registry.toJson();
    QVERIFY(QFile(root.filePath("prismlauncher.cfg")).open(QIODevice::WriteOnly));
    auto restored = InstanceStoreRegistry::fromJson(saved);
    restored.normalize({}, false);
    QVERIFY(restored.find(oldId));
    QCOMPARE(restored.find(oldId)->path, instances);
    QCOMPARE(restored.find(oldId)->canonicalPath, instances);

    InstanceStoreRegistry fresh;
    fresh.addOrUpdate(store);
    QCOMPARE(fresh.stores().constFirst().id, InstanceStoreRegistry::makeId(instances));
    store.path = instances;
    store.name = "Alias";
    fresh.addOrUpdate(store);
    QCOMPARE(fresh.stores().size(), 1);
    QCOMPARE(fresh.stores().constFirst().name, QStringLiteral("External"));
    QVERIFY(QFile::remove(root.filePath("prismlauncher.cfg")));
    QVERIFY(root.mkpath("instances/Pack"));
    QVERIFY(QFile(root.filePath("instances/Pack/instance.cfg")).open(QIODevice::WriteOnly));
    restored = InstanceStoreRegistry::fromJson(saved);
    restored.normalize({}, false);
    restored.normalize({}, false);
    QCOMPARE(restored.stores().constFirst().path, instances);
}

void InstanceStoreTest::keepsExplicitStoreLayouts()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    QVERIFY(root.mkpath("instances/Pack"));
    QVERIFY(QFile(root.filePath("instances/Pack/instance.cfg")).open(QIODevice::WriteOnly));
    InstanceStore store;
    store.path = root.path();
    store.format = InstanceStoreFormat::VanillaCompatible;
    InstanceStoreRegistry vanilla;
    vanilla.addOrUpdate(store);
    vanilla.normalize({}, false);
    QCOMPARE(vanilla.stores().constFirst().path, root.canonicalPath());

    QVERIFY(root.mkpath("Direct"));
    QVERIFY(QFile(root.filePath("Direct/instance.cfg")).open(QIODevice::WriteOnly));
    store.format = InstanceStoreFormat::Prism;
    InstanceStoreRegistry prism;
    prism.addOrUpdate(store);
    prism.normalize({}, false);
    QCOMPARE(prism.stores().constFirst().path, root.canonicalPath());
}

void InstanceStoreTest::roundTripsRegistry()
{
    InstanceStoreRegistry registry;
    InstanceStore store;
    store.id = QStringLiteral("hmcl");
    store.name = QStringLiteral("HMCL");
    store.path = QStringLiteral("D:/Projects/HMCL");
    store.format = InstanceStoreFormat::VanillaCompatible;
    store.origin = InstanceStoreOrigin::User;
    store.enabled = true;
    store.writable = false;
    registry.addOrUpdate(store);

    QString error;
    const auto restored = InstanceStoreRegistry::fromJson(registry.toJson(), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(restored.stores().size(), 1);
    const auto& actual = restored.stores().constFirst();
    QCOMPARE(actual.id, store.id);
    QCOMPARE(actual.name, store.name);
    QCOMPARE(actual.path, store.path);
    QVERIFY(actual.isVanillaCompatible());
    QVERIFY(!actual.writable);
}

void InstanceStoreTest::discardsForeignDerivedStoresButKeepsExplicitStores()
{
    QTemporaryDir first, second;
    InstanceStoreRegistry registry;
    registry.normalize(first.path(), true);
    InstanceStore explicitStore;
    explicitStore.id = "explicit-external";
    explicitStore.path = QDir(first.path()).filePath("shared-games");
    explicitStore.origin = InstanceStoreOrigin::User;
    registry.addOrUpdate(explicitStore);
    registry.normalize(second.path(), true);
    QCOMPARE(registry.stores().size(), 2);
    QVERIFY(registry.find("explicit-external"));
    QCOMPARE(registry.find("portable-userdata")->path, InstanceStoreRegistry::portableInstancesPath(second.path()));
    registry.normalize(second.path(), false);
    QCOMPARE(registry.stores().size(), 1);
    QVERIFY(registry.find("explicit-external"));
    QVERIFY(QDir(InstanceStoreRegistry::portableInstancesPath(first.path())).exists());
}

void InstanceStoreTest::resolvesCustomLayout()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QDir root(QDir(tmp.path()).canonicalPath());
    QVERIFY(root.mkpath("Prism/Artwork"));
    QVERIFY(root.mkpath("Packs/Example"));
    QVERIFY(root.mkpath("Other"));
    QFile config(root.filePath("Prism/prismlauncher.cfg"));
    auto configure = [&](const QString& instances) {
        QVERIFY(config.open(QIODevice::WriteOnly | QIODevice::Truncate));
        config.write(QString("[General]\nInstanceDir=%1\nIconsDir=Artwork\nJavaDir=../Runtimes\nAdditionalInstanceDirs=../Other\n")
                         .arg(instances).toUtf8());
        config.close();
    };
    InstanceStore store;
    store.path = root.filePath("Prism");
    store.writable = false;
    const auto instance = root.filePath("Packs/Example");
    for (const auto& path : QStringList{ "../Packs", root.filePath("Packs") }) {
        configure(path);
        InstanceStoreRegistry registry;
        QVERIFY(registry.addOrUpdate(store));
        QCOMPARE(registry.stores().size(), 1);
        const auto context = registry.contextForInstance(instance);
        QCOMPARE(context.dataRoot, store.path);
        QCOMPARE(context.instancesRoot, root.filePath("Packs"));
        QCOMPARE(context.iconsRoot, root.filePath("Prism/Artwork"));
        QCOMPARE(context.javaRoot, root.filePath("Runtimes"));
        QCOMPARE(context.librariesRoot, root.filePath("Prism/libraries"));
        InstanceStore alias;
        alias.path = context.instancesRoot;
        QVERIFY(registry.addOrUpdate(alias));
        QVERIFY(!registry.stores().first().writable);
        configure("../Other");
        auto restored = InstanceStoreRegistry::fromJson(registry.toJson());
        restored.normalize({}, false);
        QCOMPARE(restored.contextForInstance(instance).dataRoot, store.path);
        QVERIFY(!restored.stores().first().writable);
        restored.stores().first().enabled = false;
        QVERIFY(restored.contextForInstance(instance).dataRoot.isEmpty());
    }
    InstanceStoreRegistry registry;
    configure("missing");
    QVERIFY(!registry.addOrUpdate(store));
    QVERIFY(!root.exists("Prism/missing"));
    configure("..");
    QVERIFY(!registry.addOrUpdate(store));
    store.path = root.filePath("Packs");
    QVERIFY(registry.addOrUpdate(store));
    QVERIFY(registry.contextForInstance(instance).iconsRoot.isEmpty());
}

void InstanceStoreTest::verifiesExternalCacheCopies()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto previous = QDir::currentPath();
    const auto restore = qScopeGuard([previous] { QDir::setCurrent(previous); });
    QDir root(tmp.path());
    QVERIFY(root.mkpath("Luna"));
    QVERIFY(root.mkpath("Prism/instances/Test"));
    QVERIFY(root.mkpath("Prism/assets/objects/aa"));
    QVERIFY(QDir::setCurrent(root.filePath("Luna")));
    InstanceStoreRegistry registry;
    InstanceStore store;
    store.path = root.filePath("Prism/instances");
    store.writable = false;
    registry.addOrUpdate(store);
    const auto cache = ExternalPrismCache::forInstance(root.filePath("Prism/instances/Test"), &registry, QDir::currentPath());
    QVERIFY(cache.hasObjects());
    QVERIFY(root.mkpath("Custom/Test"));
    store.context.dataRoot = root.filePath("Prism");
    store.path = root.filePath("Custom");
    QVERIFY(registry.addOrUpdate(store));
    const auto custom = ExternalPrismCache::forInstance(root.filePath("Custom/Test"), &registry, QDir::currentPath());
    QVERIFY(custom.hasObjects());
    const QByteArray payload("abc");
    const auto digest = QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha1).toHex());
    const auto relative = QStringLiteral("assets/objects/aa/") + digest;
    QFile source(root.filePath("Prism/" + relative));
    QVERIFY(source.open(QIODevice::WriteOnly));
    QCOMPARE(source.write(payload), 3);
    source.close();
    QVERIFY(!cache.seed(relative, QString(40, '0'), 3));
    QVERIFY(!cache.seed(relative, digest, 4));
    QVERIFY(!cache.seed("assets/objects/../objects/aa/" + digest, digest, 3));
    QVERIFY(!QFileInfo::exists(relative));
    QVERIFY(custom.seed(relative, digest, 3));
    QFile local(relative);
    QVERIFY(local.open(QIODevice::ReadWrite));
    QCOMPARE(local.readAll(), payload);
    QCOMPARE(local.write("!"), 1);
    local.close();
    QVERIFY(!cache.seed(relative, digest, 3));
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), payload);
}

QTEST_GUILESS_MAIN(InstanceStoreTest)
#include "InstanceStore_test.moc"

