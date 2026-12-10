#include "SyncProfile.h"
#include "VanillaCompatibleProvider.h"
#include "VanillaConversion.h"
#include "settings/JSONSettingsObject.h"

#include <QFile>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class VanillaProviderSyncTest : public QObject {
    Q_OBJECT
   private slots:
    void scansAndRoundTripsSidecar();
    void scansVersionIsolatedInstance();
    void recognizesLauncherMetadata_data();
    void recognizesLauncherMetadata();
    void detectsModernForgeProfile();
    void scansHmclLoaderWithExternalGameDirectory_data();
    void scansHmclLoaderWithExternalGameDirectory();
    void installsLoaderIntoDirectIsolatedRoot();
    void rejectsConflictingSyncPlan();
    void usesBaseHashForOneSidedChanges();
    void blocksMmcOnlyExport();
    void mergesIndependentConfigChanges();
    void scansRealExternalFixtureWhenProvided();
    void writesAndReloadsLunaSettingsJson();
};

void VanillaProviderSyncTest::recognizesLauncherMetadata_data()
{
    QTest::addColumn<QString>("marker");
    QTest::addColumn<QByteArray>("contents");
    QTest::addColumn<QString>("provider");
    QTest::newRow("fold-craft") << QString(".minecraft/versions/pack/fclversion.cfg") << QByteArray(R"({"usesGlobal":false,"gameDirType":1})") << QString("fcl");
    QTest::newRow("pcl-ce") << QString(".minecraft/versions/pack/PCL/config.v1.yml")
        << QByteArray("VersionRamType: 1\n") << QString("pcl-ce");
    QTest::newRow("zalith-v2") << QString(".minecraft/versions/pack/ZalithLauncher/version.config")
        << QByteArray(R"({"isolationType":"ENABLE"})") << QString("zalith");
    QTest::newRow("zalith-v1") << QString(".minecraft/versions/pack/ZalithLauncher/VersionConfig.json")
        << QByteArray(R"({"isolation":true})") << QString("zalith");
    QTest::newRow("generic-version-config") << QString(".minecraft/versions/pack/VersionConfig.json")
        << QByteArray(R"({"isolation":true})") << QString("mojang");
    QTest::newRow("hmcl-pe") << QString(".minecraft/versions/pack/hmclpe.cfg")
        << QByteArray(R"({"gameDirSetting":{"type":1},"ramSetting":{},"pojavLauncherSetting":{}})") << QString("hmcl-pe");
    QTest::newRow("hmcl-pe-other-version") << QString(".minecraft/versions/other/hmclpe.cfg")
        << QByteArray(R"({"gameDirSetting":{"type":1},"ramSetting":{},"pojavLauncherSetting":{}})") << QString("mojang");
    QTest::newRow("colormc") << QString("game.json")
        << QByteArray(R"({"UUID":"9f386749-62fc-4e35-ba9b-6aae9ca3d0d4","Name":"Pack","Version":"1.20.1","Loader":0,"Modpack":false})") << QString("colormc");
    QTest::newRow("generic-game-json") << QString("game.json")
        << QByteArray(R"({"Name":"Pack","Version":"1.20.1","Loader":0})") << QString("mojang");
    QTest::newRow("b-launcher") << QString(".minecraft/versions/pack/blb-instance.json")
        << QByteArray(R"({"isolated":true,"maxMemory":4096})") << QString("b-launcher");
    QTest::newRow("b-launcher-default-settings") << QString(".minecraft/versions/pack/blb-instance.json")
        << QByteArray("{}") << QString("b-launcher");
    QTest::newRow("b-launcher-invalid-settings") << QString(".minecraft/versions/pack/blb-instance.json")
        << QByteArray("[]") << QString("mojang");
    QTest::newRow("amlauncher") << QString(".minecraft/versions/pack/aml_version.json")
        << QByteArray(R"({"game_version":"1.20.1","loader":"forge","loader_version":"47.4.0","pack_name":""})") << QString("amlauncher");
    QTest::newRow("amlauncher-unrelated-json") << QString(".minecraft/versions/pack/aml_version.json")
        << QByteArray(R"({"game_version":"1.20.1","loader":"forge"})") << QString("mojang");
    QTest::newRow("blockhelm") << QString(".minecraft/versions/pack/BHL/instance-settings.json")
        << QByteArray(R"({"VersionName":"pack","MinecraftVersion":"1.20.1","MemoryMb":4096})") << QString("blockhelm");
    QTest::newRow("blockhelm-generic-path") << QString(".minecraft/versions/pack/instance-settings.json")
        << QByteArray(R"({"VersionName":"pack","MinecraftVersion":"1.20.1","MemoryMb":4096})") << QString("mojang");
    QTest::newRow("bakaxl") << QString("package.info")
        << QByteArray(R"({"uuid":"9f386749-62fc-4e35-ba9b-6aae9ca3d0d4","components":[{"uid":"net.minecraft","version":"1.20.1"}]})") << QString("bakaxl");
    QTest::newRow("generic-package") << QString("package.info")
        << QByteArray(R"({"components":[{"uid":"net.minecraft","version":"1.20.1"}]})") << QString("mojang");
    QTest::newRow("curseforge") << QString("minecraftinstance.json") << QByteArray(R"({"gameVersion":"1.20.1","installedAddons":[]})") << QString("curseforge");
    QTest::newRow("ftb") << QString("instance.json") << QByteArray(R"({"id":1,"uuid":"demo","versionId":2,"mcVersion":"1.20.1","modLoader":"forge"})") << QString("ftb");
    QTest::newRow("atlauncher") << QString("instance.json") << QByteArray(R"({"launcher":{"name":"Demo","version":"1.0"}})") << QString("atlauncher");
    QTest::newRow("xmcl") << QString("instance.json") << QByteArray(R"({"name":"Demo","runtime":{"minecraft":"1.20.1"},"assignMemory":"auto"})") << QString("xmcl");
    QTest::newRow("generic-instance") << QString("instance.json") << QByteArray(R"({"name":"Demo","version":"1.0"})") << QString("mojang");
    QTest::newRow("malformed") << QString(".minecraft/versions/pack/fclversion.cfg") << QByteArray("{broken") << QString("mojang");
}

void VanillaProviderSyncTest::recognizesLauncherMetadata()
{
    QFETCH(QString, marker);
    QFETCH(QByteArray, contents);
    QFETCH(QString, provider);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto root = temp.filePath(".minecraft");
    QVERIFY(QDir().mkpath(root + "/versions/pack"));
    QFile version(root + "/versions/pack/pack.json");
    QVERIFY(version.open(QIODevice::WriteOnly));
    QVERIFY(version.write(R"({"id":"pack","type":"release"})") > 0);
    version.close();
    QFile metadata(temp.filePath(marker));
    QVERIFY(QDir().mkpath(QFileInfo(metadata).absolutePath()));
    QVERIFY(metadata.open(QIODevice::WriteOnly));
    QCOMPARE(metadata.write(contents), contents.size());
    metadata.close();
    const auto result = VanillaCompatibleProvider::scan("test", root);
    QCOMPARE(result.size(), 1);
    QCOMPARE(result.first().provenance.primaryProvider, provider);
    QVERIFY(!result.first().provenance.mixed);
    if (provider != "mojang") {
        const auto& descriptor = result.first();
        QCOMPARE(descriptor.provenance.providers.first().matchedPaths,
                 QStringList{ QDir(descriptor.root).relativeFilePath(metadata.fileName()) });
    }
}

void VanillaProviderSyncTest::scansAndRoundTripsSidecar()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto root = QDir(temp.path()).filePath(".minecraft");
    QVERIFY(QDir().mkpath(QDir(root).filePath("versions/1.20.1")));
    QFile version(QDir(root).filePath("versions/1.20.1/1.20.1.json"));
    QVERIFY(version.open(QIODevice::WriteOnly));
    version.write(R"({"id":"1.20.1","type":"release"})");
    version.close();
    auto list = VanillaCompatibleProvider::scan("hmcl", root);
    QCOMPARE(list.size(), 1);
    QCOMPARE(list.first().dialect, QStringLiteral("mojang"));
    list.first().name = "我的实例";
    QVERIFY(VanillaCompatibleProvider::saveSidecar(list.first()));
    auto loaded = VanillaCompatibleProvider::scan("hmcl", root);
    QCOMPARE(loaded.first().name, QStringLiteral("我的实例"));
}

void VanillaProviderSyncTest::scansVersionIsolatedInstance()
{
    QTemporaryDir temp;
    const auto root = QDir(temp.path()).filePath(".minecraft");
    const auto instanceRoot = QDir(root).filePath("versions/isolated");
    QVERIFY(QDir().mkpath(QDir(instanceRoot).filePath("mods")));
    QFile version(QDir(instanceRoot).filePath("isolated.json"));
    QVERIFY(version.open(QIODevice::WriteOnly));
    version.write(R"({"id":"isolated","type":"release"})");
    version.close();
    const auto list = VanillaCompatibleProvider::scan(QStringLiteral("hmcl"), root);
    QCOMPARE(list.size(), 1);
    QCOMPARE(QDir::cleanPath(list.first().root), QDir::cleanPath(instanceRoot));
    QCOMPARE(list.first().layout.mode, VanillaGameLayout::IsolatedVersionRoot);
}

void VanillaProviderSyncTest::detectsModernForgeProfile()
{
    QTemporaryDir temp;
    const auto root = QDir(temp.path()).filePath(".minecraft");
    const auto instanceRoot = QDir(root).filePath("versions/1.18.2");
    QVERIFY(QDir().mkpath(instanceRoot));
    QFile version(QDir(instanceRoot).filePath("1.18.2.json"));
    QVERIFY(version.open(QIODevice::WriteOnly));
    version.write(R"({"id":"1.18.2","jar":"1.18.2","mainClass":"cpw.mods.bootstraplauncher.BootstrapLauncher","arguments":{"game":["--launchTarget","forgeclient","--fml.forgeVersion","40.2.9","--fml.mcVersion","1.18.2"],"jvm":[]},"libraries":[{"name":"net.minecraftforge:fmlloader:1.18.2-40.2.9"}]})");
    version.close();
    const auto list = VanillaCompatibleProvider::scan(QStringLiteral("hmcl"), root);
    QCOMPARE(list.size(), 1);
    QCOMPARE(list.first().loaderType, QStringLiteral("forge"));
    QCOMPARE(list.first().loaderVersion, QStringLiteral("40.2.9"));
    QCOMPARE(list.first().minecraftVersion, QStringLiteral("1.18.2"));
}

void VanillaProviderSyncTest::scansHmclLoaderWithExternalGameDirectory_data()
{
    QTest::addColumn<QString>("loader");
    QTest::addColumn<QString>("coordinate");
    QTest::addColumn<QString>("revision");
    QTest::addColumn<bool>("modernSettings");
    QTest::newRow("cleanroom-current") << QString("cleanroom") << QString("com.cleanroommc:cleanroom:0.3.0") << QString("0.3.0") << true;
    QTest::newRow("outlands-current") << QString("outlands") << QString("top.outlands:outlands:2026.12.05") << QString("2026.12.05") << true;
    QTest::newRow("outlands-legacy") << QString("outlands") << QString("top.outlands:outlands:2026.12.05") << QString("2026.12.05") << false;
}

void VanillaProviderSyncTest::scansHmclLoaderWithExternalGameDirectory()
{
    QFETCH(QString, loader);
    QFETCH(QString, coordinate);
    QFETCH(QString, revision);
    QFETCH(bool, modernSettings);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto root = temp.filePath(".minecraft");
    const QDir versionRoot(temp.filePath(".minecraft/versions/pack"));
    const auto gameRoot = temp.filePath("external/game");
    QVERIFY(QDir().mkpath(gameRoot));
    QVERIFY(QDir().mkpath(versionRoot.path()));
    const auto write = [](const QString& path, const QJsonObject& data) {
        QFile file(path);
        const auto bytes = QJsonDocument(data).toJson();
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    const QJsonArray patches{
        QJsonObject{ { "id", "game" }, { "version", "1.12.2" } },
        QJsonObject{ { "id", loader == "outlands" ? "forge" : "cleanroom" },
                     { "libraries", QJsonArray{ QJsonObject{ { "name", "net.minecraftforge:forge:1.12.2-14.23.5.2860" } },
                                               QJsonObject{ { "name", coordinate } } } } },
    };
    QVERIFY(write(versionRoot.filePath("pack.json"), { { "id", "pack" }, { "patches", patches } }));
    if (modernSettings) {
        QVERIFY(versionRoot.mkpath(".hmcl/config"));
        QVERIFY(write(versionRoot.filePath(".hmcl/config/instance-game-settings.json"),
                      { { "overrideProperties", QJsonArray{ "runningDirectory" } }, { "runningDirectory", gameRoot } }));
    } else {
        QVERIFY(write(versionRoot.filePath("hmclversion.cfg"), { { "gameDirType", "CUSTOM" }, { "gameDir", gameRoot } }));
    }
    const auto list = VanillaCompatibleProvider::scan("hmcl", root);
    QCOMPARE(list.size(), 1);
    const auto& instance = list.first();
    QCOMPARE(instance.provenance.primaryProvider, QStringLiteral("hmcl"));
    QCOMPARE(instance.layout.mode, VanillaGameLayout::ExplicitGameDir);
    QCOMPARE(instance.layout.gameRoot, gameRoot);
    QCOMPARE(instance.layout.librariesRoot, root + "/libraries");
    QCOMPARE(instance.loaderType, loader);
    QCOMPARE(instance.loaderVersion, revision);
    QCOMPARE(instance.minecraftVersion, QStringLiteral("1.12.2"));
}

void VanillaProviderSyncTest::installsLoaderIntoDirectIsolatedRoot()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto root = QDir(temp.path()).filePath(".minecraft");
    const auto instanceRoot = QDir(root).filePath("versions/forge-pack");
    QVERIFY(QDir().mkpath(instanceRoot));
    QFile version(QDir(instanceRoot).filePath("forge-pack.json"));
    QVERIFY(version.open(QIODevice::WriteOnly));
    version.write(R"({"id":"forge-pack","inheritsFrom":"1.20.1","type":"release","libraries":[]})");
    version.close();

    VanillaLoaderInstallOptions options;
    options.versionId = QStringLiteral("forge-pack");
    options.loaderId = QStringLiteral("net.minecraftforge");
    options.loaderVersion = QStringLiteral("47.2.0");
    options.versionJson = QJsonDocument::fromJson(R"({"id":"forge","mainClass":"cpw.mods.bootstraplauncher.BootstrapLauncher",
        "arguments":{"game":["--launchTarget","forgeclient","--fml.mcVersion","1.20.1"],"jvm":[]},
        "libraries":[{"name":"net.minecraftforge:fmlloader:1.20.1-47.2.0"}]})").object();
    const auto report = VanillaConverter::installLoader(instanceRoot, options);
    QVERIFY2(report.succeeded, qPrintable(report.error));
    const auto installedId = report.destination.isEmpty() ? QStringLiteral("forge-pack-forge-47.2.0") : QFileInfo(report.destination).completeBaseName();
    QVERIFY2(QFileInfo::exists(QDir(instanceRoot).filePath(installedId + ".json")), qPrintable(QDir(instanceRoot).entryList(QDir::Files).join(',')));
    QVERIFY(!QFileInfo::exists(QDir(instanceRoot).filePath("versions/" + installedId + '/' + installedId + ".json")));
}

void VanillaProviderSyncTest::blocksMmcOnlyExport()
{
    QTemporaryDir temp;
    const auto prism = QDir(temp.path()).filePath("prism");
    QVERIFY(QDir().mkpath(prism));
    QFile pack(QDir(prism).filePath("mmc-pack.json")); QVERIFY(pack.open(QIODevice::WriteOnly)); pack.write("{}"); pack.close();
    VanillaExportOptions options;
    options.versionId = QStringLiteral("1.20.1");
    options.copyGameContent = true;
    const auto report = VanillaConverter::exportToVanilla(prism, QDir(temp.path()).filePath("vanilla"), options);
    QVERIFY(!report.succeeded);
    QVERIFY(!report.blockers.isEmpty());
}

void VanillaProviderSyncTest::rejectsConflictingSyncPlan()
{
    QTemporaryDir temp;
    const auto client = QDir(temp.path()).filePath("client");
    const auto server = QDir(temp.path()).filePath("server");
    QVERIFY(QDir().mkpath(QDir(client).filePath("config")));
    QVERIFY(QDir().mkpath(QDir(server).filePath("config")));
    QFile left(QDir(client).filePath("config/example.cfg")); QVERIFY(left.open(QIODevice::WriteOnly)); left.write("client"); left.close();
    QFile right(QDir(server).filePath("config/example.cfg")); QVERIFY(right.open(QIODevice::WriteOnly)); right.write("server"); right.close();
    SyncProfile profile; profile.id = "test"; profile.clientInstanceId = "c"; profile.serverInstanceId = "s"; profile.commonConfigs = { "config/example.cfg" };
    const auto plan = SyncEngine::plan(profile, client, server);
    QVERIFY(!plan.valid);
    QVERIFY(plan.conflicts.contains("config/example.cfg"));
}

void VanillaProviderSyncTest::usesBaseHashForOneSidedChanges()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto client = QDir(temp.path()).filePath("client");
    const auto server = QDir(temp.path()).filePath("server");
    QVERIFY(QDir().mkpath(QDir(client).filePath("config")));
    QVERIFY(QDir().mkpath(QDir(server).filePath("config")));
    const auto relative = QStringLiteral("config/example.cfg");
    QFile left(QDir(client).filePath(relative)); QVERIFY(left.open(QIODevice::WriteOnly)); left.write("changed-client"); left.close();
    QFile right(QDir(server).filePath(relative)); QVERIFY(right.open(QIODevice::WriteOnly)); right.write("base"); right.close();
    SyncProfile profile; profile.id = "test-base"; profile.clientInstanceId = "c"; profile.serverInstanceId = "s"; profile.commonConfigs = { relative };
    profile.baseHashes.insert(relative, QString::fromLatin1(QCryptographicHash::hash("base", QCryptographicHash::Sha256).toHex()));
    const auto plan = SyncEngine::plan(profile, client, server);
    QVERIFY(plan.valid);
    QCOMPARE(plan.conflicts.size(), 0);
    QCOMPARE(plan.changes.size(), 1);
    QCOMPARE(plan.changes.first().direction, QStringLiteral("client->server"));
}

void VanillaProviderSyncTest::mergesIndependentConfigChanges()
{
    QTemporaryDir temp;
    const auto client = QDir(temp.path()).filePath("client");
    const auto server = QDir(temp.path()).filePath("server");
    QDir().mkpath(QDir(client).filePath("config"));
    QDir().mkpath(QDir(server).filePath("config"));
    const auto path = QStringLiteral("config/example.cfg");
    QFile base(QDir(client).filePath(path)); QVERIFY(base.open(QIODevice::WriteOnly)); base.write("a=1\nb=1\n"); base.close();
    QFile other(QDir(server).filePath(path)); QVERIFY(other.open(QIODevice::WriteOnly)); other.write("a=1\nb=1\n"); other.close();
    SyncProfile profile; profile.id = "merge"; profile.clientInstanceId = "c"; profile.serverInstanceId = "s"; profile.commonConfigs = { path };
    profile.baseHashes.insert(path, QString::fromLatin1(QCryptographicHash::hash("a=1\nb=1\n", QCryptographicHash::Sha256).toHex()));
    profile.baseContents.insert(path, QString::fromLatin1(QByteArray("a=1\nb=1\n").toBase64()));
    QFile clientChanged(QDir(client).filePath(path)); QVERIFY(clientChanged.open(QIODevice::WriteOnly)); clientChanged.write("a=2\nb=1\n"); clientChanged.close();
    QFile serverChanged(QDir(server).filePath(path)); QVERIFY(serverChanged.open(QIODevice::WriteOnly)); serverChanged.write("a=1\nb=2\n"); serverChanged.close();
    profile.conflictPolicy = QStringLiteral("three-way");
    const auto plan = SyncEngine::plan(profile, client, server);
    QVERIFY(plan.valid);
    QCOMPARE(plan.conflicts.size(), 0);
    QCOMPARE(plan.changes.size(), 1);
    QVERIFY(plan.changes.first().content.contains("a=2"));
    QVERIFY(plan.changes.first().content.contains("b=2"));
    QVERIFY(SyncEngine::apply(profile, plan, client, server));
}

void VanillaProviderSyncTest::scansRealExternalFixtureWhenProvided()
{
    const auto root = qEnvironmentVariable("LUNA_HMCL_TEST_ROOT");
    if (root.isEmpty()) QSKIP("LUNA_HMCL_TEST_ROOT is not set");
    const auto instances = VanillaCompatibleProvider::scan(QStringLiteral("hmcl-fixture"), root);
    QVERIFY2(!instances.isEmpty(), qPrintable(root));
    QVERIFY(instances.first().layout.isValid());
    if (root.contains(QStringLiteral("PCL"), Qt::CaseInsensitive))
        QCOMPARE(instances.first().dialect, QStringLiteral("pcl"));
}

void VanillaProviderSyncTest::writesAndReloadsLunaSettingsJson()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto jsonPath = QDir(temp.path()).filePath("luna.settings.json");
    JSONSettingsObject settings(jsonPath);
    settings.registerSetting(QStringLiteral("MaxMemAlloc"), 1024);
    QVERIFY(settings.set(QStringLiteral("MaxMemAlloc"), 6144));
    QVERIFY(QFileInfo::exists(jsonPath));

    QFile json(jsonPath);
    QVERIFY(json.open(QIODevice::ReadOnly));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(json.readAll(), &error);
    QCOMPARE(error.error, QJsonParseError::NoError);
    QCOMPARE(document.object().value(QStringLiteral("formatVersion")).toInt(), 1);
    QCOMPARE(document.object().value(QStringLiteral("settings")).toObject().value(QStringLiteral("MaxMemAlloc")).toInt(), 6144);

    JSONSettingsObject reloaded(jsonPath);
    reloaded.registerSetting(QStringLiteral("MaxMemAlloc"), 1024);
    QCOMPARE(reloaded.get(QStringLiteral("MaxMemAlloc")).toInt(), 6144);
}

QTEST_GUILESS_MAIN(VanillaProviderSyncTest)
#include "VanillaProviderSync_test.moc"

