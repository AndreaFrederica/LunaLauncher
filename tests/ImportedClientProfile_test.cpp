// SPDX-License-Identifier: GPL-3.0-only
#include "VanillaConversion.h"
#include "FileOperationPool.h"
#include "archive/ArchiveWriter.h"
#include "archive/ExtractZipTask.h"
#include <QScopeGuard>
#include "VanillaCompatibleProvider.h"
#include "VanillaInstance.h"
#include "VanillaConversionTask.h"
#include "minecraft/ImportedClientProfile.h"
#include "minecraft/MinecraftClientRoute.h"
#include "minecraft/OneSixVersionFormat.h"
#include "minecraft/VersionFile.h"
#include "minecraft/LaunchProfile.h"
#include "settings/JSONSettingsObject.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>
#include <QThread>
#include <atomic>

namespace {
bool put(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QJsonObject read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}
QJsonObject sourceProfile()
{
    return QJsonDocument::fromJson(R"({
      "id":"AnotherCore", "minecraftVersion":"1.20.1", "mainClass":"example.CustomMain",
      "minecraftArguments":"--gameDir ${game_directory}",
      "javaVersion":{"majorVersion":17,"component":"java-runtime-gamma"},
      "downloads":{"client":{"url":"https:\u002f\u002fexample.org/versions/1.20.1/client.jar","sha1":"0000000000000000000000000000000000000000","size":20}},
      "assetIndex":{"id":"custom","url":"https:\u002f\u002fexample.org/assets.json","sha1":"","size":0,"totalSize":0},
      "libraries":[]
    })").object();
}
bool seed(const QString& root)
{
    return put(QDir(root).filePath("versions/AnotherCore/AnotherCore.json"), QJsonDocument(sourceProfile()).toJson())
        && put(QDir(root).filePath("versions/AnotherCore/AnotherCore.jar"), "modified-client-fixture")
        && put(QDir(root).filePath("versions/AnotherCore/config/example.cfg"), "keep=true");
}
}

class ImportedClientProfileTest : public QObject
{
    Q_OBJECT
private slots:
    void loaderJavaDefaults_data()
    {
        QTest::addColumn<QString>("component");
        QTest::addColumn<QString>("version");
        QTest::addColumn<QString>("library");
        QTest::addColumn<int>("major");
        QTest::addColumn<QString>("runtime");
        QTest::newRow("cleanroom-legacy") << QString("com.cleanroommc.cleanroom") << QString("0.4.4-alpha")
            << QString() << 21 << QString("java-runtime-delta");
        QTest::newRow("cleanroom-current") << QString("com.cleanroommc.cleanroom") << QString("0.5.0-alpha")
            << QString() << 25 << QString("java-runtime-epsilon");
        QTest::newRow("outlands-current") << QString("top.outlands.outlands") << QString("2026.12.05")
            << QString() << 25 << QString("java-runtime-epsilon");
        QTest::newRow("outlands-under-forge-uid") << QString("net.minecraftforge") << QString("Outlands-2026.11.20")
            << QString("top.outlands:outlands:2026.11.20") << 25 << QString("java-runtime-epsilon");
        QTest::newRow("normal-forge") << QString("net.minecraftforge") << QString("14.23.5.2860")
            << QString("net.minecraftforge:forge:1.12.2-14.23.5.2860") << 8 << QString("jre-legacy");
    }

    void loaderJavaDefaults()
    {
        QFETCH(QString, component);
        QFETCH(QString, version);
        QFETCH(QString, library);
        QFETCH(int, major);
        QFETCH(QString, runtime);
        LaunchProfile launch;
        QList<int> baseMajors{ 8 };
        launch.applyCompatibleJavaMajors(baseMajors);
        launch.applyCompatibleJavaName("jre-legacy");
        if (!library.isEmpty())
            launch.applyLibrary(std::make_shared<Library>(library), RuntimeContext{});
        launch.applyLoaderJavaDefaults({ { component, version } });
        QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ major });
        QCOMPARE(launch.getCompatibleJavaName(), runtime);
    }

    void labyModJavaOverridesMinecraft()
    {
        const auto manifest = QJsonDocument::fromJson(R"({
            "formatVersion": 1,
            "uid": "net.labymod",
            "version": "test",
            "javaVersion": {"majorVersion": 21, "component": "java-runtime-delta"}
        })");
        const auto labyModResult = OneSixVersionFormat::versionFileFromJson(manifest, "net.labymod.json", false);
        if (!labyModResult) QFAIL(qPrintable(labyModResult.error()));
        const auto& labyMod = *labyModResult;
        LaunchProfile launch;
        launch.applyMinecraftVersion("1.20.1");
        QList<int> minecraftMajors{ 17 };
        launch.applyCompatibleJavaMajors(minecraftMajors);
        launch.applyCompatibleJavaName("java-runtime-gamma");
        labyMod->applyTo(&launch, RuntimeContext{});
        launch.applyLoaderJavaDefaults({ { "net.labymod", "test" } }, labyMod.get());
        QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ 21 });
        QCOMPARE(launch.getCompatibleJavaName(), QString("java-runtime-delta"));
    }

    void packJavaOverridesLoaderAndSelectsMatchingRuntime()
    {
        LaunchProfile launch;
        launch.applyMinecraftVersion("1.12.2");
        launch.applyLoaderJavaDefaults({ { "com.cleanroommc.cleanroom", "0.4.0" } });
        QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ 21 });
        launch.applyPackJava({ { "compatible", QJsonArray{ 21, 25, 21 } }, { "recommended", 25 } });
        QCOMPARE(launch.getCompatibleJavaMajors(), (QList<int>{ 25, 21 }));
        QCOMPARE(launch.recommendedJavaMajor(), 25);
        QCOMPARE(launch.getCompatibleJavaName(), QString("java-runtime-epsilon"));
        QCOMPARE(launch.runtimeForJavaMajor(21), QString("java-runtime-delta"));
        launch.clear();
        QCOMPARE(launch.recommendedJavaMajor(), 0);
    }

    void packJavaRecommendationDoesNotExtendWhitelist()
    {
        LaunchProfile launch;
        launch.applyMinecraftVersion("1.18.2");
        launch.applyLoaderJavaDefaults({});
        launch.applyPackJava({ { "recommended", 21 } });
        QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ 17 });
        QCOMPARE(launch.getCompatibleJavaName(), QString("java-runtime-beta"));
        QCOMPARE(launch.recommendedJavaMajor(), 0);
        launch.applyPackJava({ { "compatible", QJsonArray{ 25 } }, { "recommended", 21 } });
        QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ 25 });
        QCOMPARE(launch.recommendedJavaMajor(), 0);
    }

    void packJavaInvalidListKeepsDefaults()
    {
        for (const auto& invalid : { QJsonArray{}, QJsonArray{ 8, -1 }, QJsonArray{ 8, "21" }, QJsonArray{ 17.5 } }) {
            LaunchProfile launch;
            launch.applyMinecraftVersion("1.20.1");
            launch.applyLoaderJavaDefaults({});
            launch.applyPackJava({ { "compatible", invalid } });
            QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ 17 });
        }
    }

    void packJavaLocalOnlyMajorDoesNotReuseMinecraftRuntime()
    {
        LaunchProfile launch;
        launch.applyMinecraftVersion("1.12.2");
        launch.applyLoaderJavaDefaults({});
        launch.applyPackJava({ { "compatible", QJsonArray{ 11 } } });
        QCOMPARE(launch.getCompatibleJavaMajors(), QList<int>{ 11 });
        QVERIFY(launch.getCompatibleJavaName().isEmpty());
    }

    void legacyMetaJavaFields()
    {
        const auto check = [](QJsonObject meta, int expected, const QString& runtime) {
            meta.insert("formatVersion", 1);
            meta.insert("uid", "net.minecraft");
            meta.insert("version", "1.12.2");
            const auto file = OneSixVersionFormat::versionFileFromJson(QJsonDocument(meta), "net.minecraft.json", false);
            if (!file) QFAIL(qPrintable(file.error()));
            LaunchProfile profile;
            (*file)->applyTo(&profile, RuntimeContext{});
            profile.applyLoaderJavaDefaults({});
            profile.applyPackJava({});
            QCOMPARE(profile.getCompatibleJavaMajors(), QList<int>{ expected });
            QCOMPARE(profile.getCompatibleJavaName(), runtime);
            QCOMPARE(profile.recommendedJavaMajor(), 0);
        };
        check({}, 8, "jre-legacy");
        check({ { "compatibleJavaMajors", QJsonArray{ 17 } } }, 17, "java-runtime-gamma");
        check({ { "compatibleJavaName", "custom-legacy" } }, 8, "custom-legacy");
        const QJsonObject mojang{ { "majorVersion", 21 }, { "component", "java-runtime-delta" } };
        check({ { "javaVersion", mojang } }, 21, "java-runtime-delta");
        check({ { "compatibleJavaMajors", QJsonArray{} }, { "compatibleJavaName", "" }, { "javaVersion", mojang } },
              21, "java-runtime-delta");
        check({ { "compatibleJavaMajors", QJsonArray{ 8 } }, { "compatibleJavaName", "custom-legacy" },
                { "javaVersion", mojang } }, 8, "custom-legacy");
    }

    void legacyRuntimeSurvivesPackPreference()
    {
        LaunchProfile profile;
        profile.applyMinecraftVersion("1.18.2");
        QList<int> majors{ 17 };
        profile.applyCompatibleJavaMajors(majors);
        profile.applyCompatibleJavaName("java-runtime-beta");
        profile.applyLoaderJavaDefaults({});
        profile.applyPackJava({ { "compatible", QJsonArray{ 17, 21 } }, { "recommended", 21 } });
        QCOMPARE(profile.getCompatibleJavaName(), QString("java-runtime-delta"));
        QCOMPARE(profile.runtimeForJavaMajor(17), QString("java-runtime-beta"));
        QVERIFY(profile.runtimeForJavaMajor(8).isEmpty());
    }

    void importedNeoForgeVersion()
    {
        auto profile = QJsonDocument::fromJson(R"({
            "inheritsFrom": "1.20.1",
            "libraries": [{"name": "net.neoforged.fancymodloader:loader:47.2.2"}],
            "arguments": {"game": ["--launchTarget", "forgeclient", "--fml.forgeVersion", "47.1.106"]}
        })").object();
        QCOMPARE(VanillaCompatibleProvider::detectedLoaderType(profile), QString("neoforge"));
        QCOMPARE(VanillaCompatibleProvider::detectedLoaderVersion(profile), QString("47.1.106"));

        profile = QJsonDocument::fromJson(R"({
            "inheritsFrom": "1.21.1",
            "libraries": [
                {"name": "net.neoforged.fancymodloader:loader:4.0.45"},
                {"name": "net.neoforged:neoforge:21.1.268"}
            ]
        })").object();
        QCOMPARE(VanillaCompatibleProvider::detectedLoaderVersion(profile), QString("21.1.268"));
    }

    void minecraftJavaDefaults_data()
    {
        QTest::addColumn<QString>("version");
        QTest::addColumn<int>("major");
        QTest::addColumn<QString>("runtime");
        QTest::newRow("classic") << QString("rd-132211") << 8 << QString("jre-legacy");
        QTest::newRow("last-java8-release") << QString("1.16.5") << 8 << QString("jre-legacy");
        QTest::newRow("first-java16-snapshot") << QString("21w19a") << 16 << QString("java-runtime-alpha");
        QTest::newRow("java16-release") << QString("1.17.1") << 16 << QString("java-runtime-alpha");
        QTest::newRow("last-java16-prerelease") << QString("1.18-pre1") << 16 << QString("java-runtime-alpha");
        QTest::newRow("first-java17-prerelease") << QString("1.18-pre2") << 17 << QString("java-runtime-beta");
        QTest::newRow("first-java17-gamma") << QString("22w18a") << 17 << QString("java-runtime-gamma");
        QTest::newRow("java17-snapshot-runtime") << QString("1.20.2-pre4") << 17 << QString("java-runtime-gamma-snapshot");
        QTest::newRow("last-java17-release") << QString("1.20.4") << 17 << QString("java-runtime-gamma");
        QTest::newRow("potato-exception") << QString("24w14potato") << 17 << QString("java-runtime-gamma");
        QTest::newRow("first-java21-snapshot") << QString("24w14a") << 21 << QString("java-runtime-delta");
        QTest::newRow("first-java21-release") << QString("1.20.5") << 21 << QString("java-runtime-delta");
        QTest::newRow("last-java21-release") << QString("1.21.11") << 21 << QString("java-runtime-delta");
        QTest::newRow("first-java25-snapshot") << QString("26.1-snapshot-1") << 25 << QString("java-runtime-epsilon");
        QTest::newRow("java25-april-fools") << QString("26w14a") << 25 << QString("java-runtime-epsilon");
        QTest::newRow("java25-release") << QString("26.4") << 25 << QString("java-runtime-epsilon");
        QTest::newRow("unknown-profile") << QString("Custom Pack") << 0 << QString();
    }

    void minecraftJavaDefaults()
    {
        QFETCH(QString, version);
        QFETCH(int, major);
        QFETCH(QString, runtime);

        LaunchProfile launch;
        launch.applyMinecraftVersion(version);
        launch.applyLoaderJavaDefaults({});
        const auto patch = VanillaCompatibleProvider::prismRuntimePatch({}, "net.minecraft", version, false);
        const auto expectedMajors = major > 0 ? QList<int>{ major } : QList<int>{};
        QCOMPARE(launch.getCompatibleJavaMajors(), expectedMajors);
        QCOMPARE(launch.getCompatibleJavaName(), runtime);
        QCOMPARE(patch.value("compatibleJavaMajors").toArray(), major > 0 ? QJsonArray{ major } : QJsonArray{});
        QCOMPARE(patch.value("compatibleJavaName").toString(), runtime);
    }

    void minecraftJavaFallbackPreservesExplicitMetadata()
    {
        LaunchProfile launch;
        launch.applyMinecraftVersion("1.12.2");
        QList<int> majors{ 21, 25 };
        launch.applyCompatibleJavaMajors(majors);
        launch.applyCompatibleJavaName("java-runtime-epsilon");
        launch.applyLoaderJavaDefaults({});
        QCOMPARE(launch.getCompatibleJavaMajors(), majors);
        QCOMPARE(launch.getCompatibleJavaName(), QString("java-runtime-epsilon"));
    }

    void extractsSameFilesWithSerialAndAutomaticLimits()
    {
        QTemporaryDir temp;
        const auto zip = temp.filePath("pack.zip");
        MMCZip::ArchiveWriter writer(zip);
        QVERIFY(writer.open());
        QByteArray data(1024 * 1024, 'x');
        for (int i = 0; i < 64; ++i) {
            data[0] = static_cast<char>(i);
            QVERIFY(writer.addFile(QString("pack/mods/%1.jar").arg(i), data));
        }
        QVERIFY(writer.close());
        auto& pool = fileOperationPool();
        const int original = pool.maxThreadCount();
        auto restore = qScopeGuard([&] { pool.setMaxThreadCount(original); });
        for (int limit : {1, original}) {
            pool.setMaxThreadCount(limit);
            QTemporaryDir output;
            MMCZip::ExtractZipTask task(zip, QDir(output.path()), "pack/");
            QElapsedTimer timer;
            timer.start();
            QSignalSpy finished(&task, &Task::finished);
            task.start();
            QVERIFY(task.isFinished() || finished.wait(30000));
            QVERIFY2(task.wasSuccessful(), qPrintable(task.failReason()));
            qInfo() << "Extracted 64 MiB with thread limit" << limit << "in" << timer.elapsed() << "ms";
            for (int i = 0; i < 64; ++i) {
                QFile file(output.filePath(QString("mods/%1.jar").arg(i)));
                QVERIFY(file.open(QIODevice::ReadOnly));
                data[0] = static_cast<char>(i);
                QCOMPARE(file.readAll(), data);
            }
        }
    }

    void retainsOrderedRepeatedJvmOptions()
    {
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        auto profile = sourceProfile();
        const QJsonArray expected{
            "-Djna.tmpdir=${natives_directory}", "-Dio.netty.native.workdir=${natives_directory}",
            "-Dtest.brand=${launcher_name}-${launcher_version}",
            "--enable-native-access", "ALL-UNNAMED",
            "--add-opens", "java.base/java.io=ALL-UNNAMED",
            "--add-opens", "java.base/java.lang=ALL-UNNAMED",
            "--add-exports", "java.base/jdk.internal.misc=ALL-UNNAMED",
            "--add-exports", "java.base/jdk.internal.misc=ALL-UNNAMED"
        };
        auto sourceJvm = expected;
        sourceJvm.append("-cp"); sourceJvm.append("${classpath}");
        profile.insert("arguments", QJsonObject{{"jvm", sourceJvm}});
        QVERIFY(put(QDir(source).filePath("versions/AnotherCore/AnotherCore.json"), QJsonDocument(profile).toJson()));
        const auto target = temp.filePath("mmc");
        const auto report = VanillaConverter::importToPrism(QDir(source).filePath("versions/AnotherCore"), target);
        QVERIFY2(report.succeeded, qPrintable(report.error));
        const auto patch = read(QDir(target).filePath("patches/net.minecraft.json"));
        QCOMPARE(patch.value("+jvmArgs").toArray(), expected);
        // Verify the MMC parser and final launch profile retain the same order.
        const auto parsedResult = OneSixVersionFormat::versionFileFromJson(QJsonDocument(patch), "net.minecraft.json", false);
        if (!parsedResult) QFAIL(qPrintable(parsedResult.error()));
        const auto& parsed = *parsedResult;
        QVERIFY(parsed);
        LaunchProfile launch;
        parsed->applyTo(&launch, RuntimeContext{});
        QStringList tokens;
        for (const auto& value : expected) tokens.append(value.toString());
        QCOMPARE(launch.getAddnJvmArguments(), tokens);
    }

    void keepsMavenPathForModuleLibraries()
    {
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        auto profile = sourceProfile();
        const auto known = [](const QString& name, const QByteArray& bytes) {
            return QJsonObject{{"name", name}, {"downloads", QJsonObject{{"artifact", QJsonObject{
                {"sha1", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex())},
                {"size", bytes.size()}, {"url", ""}}}}}};
        };
        auto relocated = known("com.google.guava:guava:31.1-jre", "guava");
        auto artifact = relocated.value("downloads").toObject().value("artifact").toObject();
        artifact.insert("path", "renamed/guava.jar");
        relocated.insert("downloads", QJsonObject{{"artifact", artifact}});
        profile.insert("libraries", QJsonArray{
            known("net.sf.jopt-simple:jopt-simple:5.0.4", "jopt-simple"),
            relocated,
            known("example:patched:1", "original"),
            QJsonObject{{"name", "example:custom:1.0"},
                        {"downloads", QJsonObject{{"artifact", QJsonObject{{"path", "custom.jar"}}}}}}
        });
        QVERIFY(put(QDir(source).filePath("versions/AnotherCore/AnotherCore.json"), QJsonDocument(profile).toJson()));
        QVERIFY(put(QDir(source).filePath("libraries/net/sf/jopt-simple/jopt-simple/5.0.4/jopt-simple-5.0.4.jar"), "jopt-simple"));
        QVERIFY(put(QDir(source).filePath("libraries/renamed/guava.jar"), "guava"));
        QVERIFY(put(QDir(source).filePath("libraries/example/patched/1/patched-1.jar"), "modified"));
        QVERIFY(put(QDir(source).filePath("libraries/custom.jar"), "custom"));

        const auto target = temp.filePath("mmc");
        const auto report = VanillaConverter::importToPrism(QDir(source).filePath("versions/AnotherCore"), target);
        QVERIFY2(report.succeeded, qPrintable(report.error));
        const auto patch = read(QDir(target).filePath("patches/net.minecraft.json"));
        const auto libraries = patch.value("libraries").toArray();
        QCOMPARE(libraries.size(), 4);
        QCOMPARE(report.libraryChecks.at(2).toObject().value("comparison").toString(), QString("differs-from-profile"));
        QCOMPARE(libraries.at(3).toObject().value("MMC-hint").toString(), QString("local"));
        QVERIFY(!libraries.at(0).toObject().contains("MMC-hint"));
        QVERIFY(!libraries.at(0).toObject().contains("MMC-filename"));
        QVERIFY(!libraries.at(1).toObject().contains("MMC-hint"));
        QVERIFY(!libraries.at(1).toObject().contains("MMC-filename"));
        QVERIFY(libraries.at(2).toObject().value("MMC-hint").toString() == "local");
        QVERIFY(QFileInfo::exists(QDir(target).filePath("libraries/net/sf/jopt-simple/jopt-simple/5.0.4/jopt-simple-5.0.4.jar")));
        QVERIFY(QFileInfo::exists(QDir(target).filePath("libraries/com/google/guava/guava/31.1-jre/guava-31.1-jre.jar")));
        QVERIFY(QFileInfo::exists(QDir(target).filePath("libraries/example/custom/1.0/custom.jar")));
        QCOMPARE(report.libraryChecks.last().toObject().value("comparison").toString(), QString("unverified"));
    }

    void copyingReportsRealProgressAndCancels_data()
    {
        QTest::addColumn<bool>("vanilla");
        QTest::newRow("MMC") << false;
        QTest::newRow("vanilla") << true;
    }

    void copyingReportsRealProgressAndCancels()
    {
        QFETCH(bool, vanilla);
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        QVERIFY(put(QDir(source).filePath("versions/AnotherCore/mods/large.jar"), QByteArray(4 * 1024 * 1024, 'x')));
        const auto target = temp.filePath(vanilla ? "store/versions/Imported" : "mmc");
        QVERIFY(QDir().mkpath(QFileInfo(target).absolutePath()));
        bool cancel = false, measured = false;
        VanillaImportOptions options;
        options.feedback.cancelled = [&] { return cancel; };
        options.feedback.progress = [&](const VanillaConversionProgress& progress) {
            if (progress.unit == "bytes" && progress.current > 0 && progress.current < progress.total) {
                measured = true;
                cancel = true;
            }
        };
        const auto version = QDir(source).filePath("versions/AnotherCore");
        const auto report = vanilla ? VanillaConverter::importToVanilla(version, target, options)
                                    : VanillaConverter::importToPrism(version, target, options);
        QVERIFY(measured);
        QVERIFY(!report.succeeded);
        QVERIFY(!report.error.isEmpty());
        QVERIFY(!QFileInfo::exists(target));
        QVERIFY(QDir(QFileInfo(target).absolutePath()).entryList({QFileInfo(target).fileName() + ".tmp-*"}, QDir::Dirs).isEmpty());
        QCOMPARE(QFileInfo(QDir(source).filePath("versions/AnotherCore/mods/large.jar")).size(), qint64(4 * 1024 * 1024));
    }

    void workerKeepsEventLoopResponsive()
    {
        auto* launcherThread = QThread::currentThread();
        std::atomic_bool observed = false, offThread = false;
        VanillaConversionTask task([&](const VanillaConversionFeedback& feedback) {
            offThread = QThread::currentThread() != launcherThread;
            feedback.update("copying", 1, 2, "files", "first.jar");
            // Completion depends on the main thread receiving real progress.
            QElapsedTimer deadline; deadline.start();
            while (!observed && !feedback.cancelled() && deadline.elapsed() < 3000) QThread::msleep(1);
            VanillaConversionReport report;
            report.succeeded = observed.load();
            return report;
        });
        connect(&task, &Task::progress, this, [&](qint64 current, qint64 total) {
            if (current == 1 && total == 2) observed = true;
        });
        QSignalSpy updates(&task, &Task::stepProgress);
        task.start();
        QTRY_VERIFY_WITH_TIMEOUT(task.isFinished(), 5000);
        QVERIFY(task.wasSuccessful());
        QVERIFY(offThread);
        QVERIFY(!updates.isEmpty());
    }

    void clientNameAndForgeIgnoreList_data()
    {
        QTest::addColumn<bool>("keepName");
        QTest::newRow("original") << true;
        QTest::newRow("content-hash") << false;
    }

    void clientNameAndForgeIgnoreList()
    {
        QFETCH(bool, keepName);
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        VanillaImportOptions options;
        options.keepClientFilename = keepName;
        const auto target = temp.filePath("instance");
        const auto report = VanillaConverter::importToPrism(QDir(source).filePath("versions/AnotherCore"), target, options);
        QVERIFY2(report.succeeded, qPrintable(report.error));
        const auto patch = read(QDir(target).filePath("patches/net.minecraft.json"));
        const auto name = patch.value("mainJar").toObject().value("MMC-filename").toString();
        const auto expected = keepName ? QStringLiteral("AnotherCore.jar")
            : "imported-client-" + report.clientArtifact.value("sha256").toString().left(24) + ".jar";
        QCOMPARE(name, expected);
        const auto actual = QDir(target).filePath("libraries/" + name);
        QVERIFY(QFileInfo::exists(actual));
        const auto argument = QStringLiteral("-DignoreList=asm,1.20.1.jar");
        const auto updated = MinecraftClientRoute::includeClientInForgeIgnoreList(argument, actual);
        QVERIFY(updated.mid(13).split(',').contains(name));
        QCOMPARE(MinecraftClientRoute::includeClientInForgeIgnoreList(updated, actual), updated);
        QCOMPARE(MinecraftClientRoute::includeClientInForgeIgnoreList("-Dother=1.20.1.jar", actual), QString("-Dother=1.20.1.jar"));
    }

    void preservesUnknownModifiedClient()
    {
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        const auto target = temp.filePath("mmc");
        const auto report = VanillaConverter::importToPrism(QDir(source).filePath("versions/AnotherCore"),target);
        QVERIFY2(report.succeeded,qPrintable(report.error));
        QCOMPARE(report.clientArtifact.value("comparison").toString(),QString("differs-from-profile"));
        QCOMPARE(report.clientArtifact.value("sha256").toString(),QString::fromLatin1(QCryptographicHash::hash("modified-client-fixture",QCryptographicHash::Sha256).toHex()));
        const auto patch = read(QDir(target).filePath("patches/net.minecraft.json"));
        QCOMPARE(patch.value("version").toString(),QString("1.20.1"));
        QCOMPARE(patch.value("mainClass").toString(),QString("example.CustomMain"));
        QCOMPARE(patch.value("compatibleJavaMajors").toArray(),QJsonArray{17});
        QVERIFY(!patch.value("downloads").toObject().contains("client"));
        const auto mainJar = patch.value("mainJar").toObject();
        QCOMPARE(mainJar.value("MMC-hint").toString(),QString("local"));
        QString error;
        QVERIFY(ImportedClientProfile::verifyClient(QDir(target).filePath("libraries/"+mainJar.value("MMC-filename").toString()),report.clientArtifact,&error));
        QCOMPARE(read(QDir(target).filePath("luna-imported/source-profile.json")),sourceProfile());
        QCOMPARE(read(QDir(source).filePath("versions/AnotherCore/AnotherCore.json")),sourceProfile());
    }

    void localClientNeverDownloadsReplacement()
    {
        QTemporaryDir temp;
        const auto jar = temp.filePath("core.jar");
        QVERIFY(put(jar,"preserved"));
        const auto record = ImportedClientProfile::inspectClient(jar,{});
        ProblemContainer problems;
        const auto libraryResult = OneSixVersionFormat::libraryFromJson(problems,ImportedClientProfile::localMainJar(record,"core.jar"),"test");
        if (!libraryResult) QFAIL(qPrintable(libraryResult.error()));
        const auto& library = *libraryResult;
        RuntimeContext runtime;
        runtime.system = "windows"; runtime.javaArchitecture = "64";
        QStringList errors;
        QVERIFY(library->getDownloads(runtime,nullptr,errors,temp.path()).isEmpty());
        QVERIFY(errors.isEmpty());
        QVERIFY(put(jar,"tampered"));
        QVERIFY(library->getDownloads(runtime,nullptr,errors,temp.path()).isEmpty());
        QVERIFY(!errors.isEmpty());
        errors.clear();
        QVERIFY(QFile::remove(jar));
        QVERIFY(library->getDownloads(runtime,nullptr,errors,temp.path()).isEmpty());
        QVERIFY(!errors.isEmpty());
    }

    void rawImportRenamesAndProtectsClient()
    {
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        QVERIFY(put(QDir(source).filePath("instance.json"),
                    R"({"name":"Example","runtime":{"minecraft":"1.20.1"},"assignMemory":"auto"})"));
        QVERIFY(put(QDir(source).filePath("versions/AnotherCore/aml_version.json"),
                    R"({"game_version":"1.20.1","loader":"forge","loader_version":"47.4.0","pack_name":""})"));
        const auto target = temp.filePath("store/.minecraft/versions/Renamed");
        const auto library = QStringLiteral("libraries/com/example/core/1.0/core-1.0.jar");
        QVERIFY(put(QDir(source).filePath(library), "bundled-library"));
        for (int i = 0; i < 64; ++i)
            QVERIFY(put(QDir(source).filePath(QString("libraries/com/example/module%1/1.0/file.jar").arg(i)), "module"));
        QVERIFY(QDir().mkpath(QFileInfo(target).absolutePath()));
        const auto report = VanillaConverter::importToVanilla(QDir(source).filePath("versions/AnotherCore"),target);
        QVERIFY2(report.succeeded,qPrintable(report.error));
        QFile copiedLibrary(temp.filePath("store/.minecraft/" + library));
        QVERIFY(copiedLibrary.open(QIODevice::ReadOnly));
        QCOMPARE(copiedLibrary.readAll(), QByteArray("bundled-library"));
        const auto raw = read(QDir(target).filePath("Renamed.json"));
        QCOMPARE(raw.value("id").toString(),QString("Renamed"));
        QCOMPARE(raw.value("jar").toString(),QString("Renamed"));
        QVERIFY(!raw.value("downloads").toObject().contains("client"));
        for (const auto& name : {"mmc-pack.json","instance.cfg","patches"}) QVERIFY(!QFileInfo(QDir(target).filePath(name)).exists());
        const auto descriptors = VanillaCompatibleProvider::scan("test",temp.filePath("store"));
        QCOMPARE(descriptors.size(),1);
        QVERIFY(descriptors.first().layout.isolated);
        QVERIFY(descriptors.first().provenance.hasProvider("xmcl"));
        QVERIFY(descriptors.first().provenance.hasProvider("amlauncher"));
        QVERIFY(descriptors.first().provenance.mixed);
        QVERIFY(!descriptors.first().provenance.hasProvider("hmcl"));
        auto global = std::make_unique<JSONSettingsObject>(temp.filePath("global.json"));
        for (const auto& key : { "ShowGameTime", "RecordGameTime", "PreLoadCommand", "PreLaunchCommand", "WrapperCommand", "PostExitCommand",
                                 "ShowConsole", "AutoCloseConsole", "ShowConsoleOnError", "LogPrePostOutput", "ConsoleMaxLines", "ConsoleOverflowStop" })
            global->registerSetting(key, false);
        auto settings = std::make_unique<JSONSettingsObject>(QDir(target).filePath("luna.settings.json"));
        VanillaInstance instance(global.get(),std::move(settings),descriptors.first());
        QString error;
        QVERIFY2(instance.validateClientArtifact(&error),qPrintable(error));
        QVERIFY(put(QDir(target).filePath("Renamed.jar"),"tampered"));
        QVERIFY(!instance.validateClientArtifact(&error));
        QVERIFY(!error.isEmpty());
        QVERIFY(QFile::remove(QDir(target).filePath("Renamed.jar")));
        QVERIFY(!instance.validateClientArtifact(&error));
    }

    void inheritedProfilePrefersOwnPatchedClient()
    {
        QTemporaryDir temp;
        const auto root = temp.path();
        QVERIFY(put(temp.filePath("versions/base/base.json"),R"({"id":"1.20.1","mainClass":"net.minecraft.client.main.Main"})"));
        QVERIFY(put(temp.filePath("versions/base/base.jar"),"official"));
        QVERIFY(put(temp.filePath("versions/custom/custom.json"),R"({"id":"custom","inheritsFrom":"base"})"));
        QVERIFY(put(temp.filePath("versions/custom/custom.jar"),"patched"));
        const auto layout = detectVanillaInstanceLayout(root,"custom");
        QCOMPARE(layout.clientJar,temp.filePath("versions/custom/custom.jar"));
        const auto direct = detectVanillaInstanceLayout(temp.filePath("versions/custom"));
        QCOMPARE(direct.clientJar,layout.clientJar);
    }

    void detectsGtnhBaseAndPreservesPlatformArguments()
    {
        const auto profile = QJsonDocument::fromJson(R"({"id":"GTNH-custom",
          "libraries":[{"name":"net.minecraftforge:forge:1.7.10-10.13.4.1614-1.7.10:universal"}],
          "javaVersion":{"majorVersion":25},"mainClass":"org.jackhuang.hmcl.HMCLMultiMCBootstrap",
          "arguments":{"game":["--example","value with spaces"],"jvm":["-cp","${classpath}","-Djava.system.class.loader=example.RfbLoader",
            {"rules":[{"action":"allow","os":{"name":"osx"}}],"value":"-XstartOnFirstThread"}]}})").object();
        QCOMPARE(VanillaCompatibleProvider::detectedMinecraftVersion(profile),QString("1.7.10"));
        const auto patch = VanillaCompatibleProvider::prismRuntimePatch(profile,"net.minecraft","1.7.10",false);
        const auto jvm = patch.value("+jvmArgs").toArray();
        QVERIFY(!jvm.contains("-cp"));
        QVERIFY(!jvm.contains("${classpath}"));
        QVERIFY(jvm.contains("-Djava.system.class.loader=example.RfbLoader"));
#ifndef Q_OS_MACOS
        QVERIFY(!jvm.contains("-XstartOnFirstThread"));
#endif
        QVERIFY(patch.value("minecraftArguments").toString().contains("\"value with spaces\""));
        QCOMPARE(patch.value("compatibleJavaMajors").toArray(),QJsonArray{25});
    }

    void legacyRuntimeKeepsJava8Default()
    {
        QJsonObject profile{{"mainClass","net.minecraft.launchwrapper.Launch"}};
        auto patch = VanillaCompatibleProvider::prismRuntimePatch(profile,"net.minecraft","1.12.2",false);
        QCOMPARE(patch.value("compatibleJavaMajors").toArray(),QJsonArray{8});
        profile.insert("javaVersion",QJsonObject{{"majorVersion",17}});
        patch = VanillaCompatibleProvider::prismRuntimePatch(profile,"net.minecraft","1.6.4",false);
        QCOMPARE(patch.value("compatibleJavaMajors").toArray(),QJsonArray{17});
    }

    void mixedGameArgumentsKeepForgeAndOptiFineTweakers()
    {
        const auto profile = QJsonDocument::fromJson(R"({
            "minecraftArguments":"--gameDir ${game_directory} --assetsDir ${assets_root} --tweakClass net.minecraftforge.fml.common.launcher.FMLTweaker",
            "arguments":{"game":["--tweakClass","optifine.OptiFineTweaker"]}
        })").object();
        const auto patch = VanillaCompatibleProvider::prismRuntimePatch(profile, "net.minecraft", "1.12.2", false);
        QCOMPARE(patch.value("minecraftArguments").toString(),
                 QStringLiteral("--gameDir ${game_directory} --assetsDir ${assets_root} --tweakClass net.minecraftforge.fml.common.launcher.FMLTweaker --tweakClass optifine.OptiFineForgeTweaker"));
    }

    void rejectsBrokenInheritanceAndParentCollision()
    {
        QTemporaryDir temp;
        const auto source = temp.filePath("source");
        QVERIFY(seed(source));
        auto profile = sourceProfile();
        profile.insert("inheritsFrom","missing");
        const auto file = QDir(source).filePath("versions/AnotherCore/AnotherCore.json");
        QVERIFY(put(file,QJsonDocument(profile).toJson()));
        for (bool vanilla : {false,true}) {
            const auto target = temp.filePath(vanilla ? "raw/versions/child" : "mmc");
            const auto report = vanilla ? VanillaConverter::importToVanilla(QDir(source).filePath("versions/AnotherCore"),target)
                                        : VanillaConverter::importToPrism(QDir(source).filePath("versions/AnotherCore"),target);
            QVERIFY(!report.succeeded);
            QVERIFY(!report.error.isEmpty());
            QVERIFY(!QFileInfo::exists(target));
        }
        QVERIFY(put(QDir(source).filePath("versions/missing/missing.json"),R"({"id":"1.20.1","inheritsFrom":"AnotherCore"})"));
        auto report = VanillaConverter::importToPrism(QDir(source).filePath("versions/AnotherCore"),temp.filePath("cycle"));
        QVERIFY(!report.succeeded);
        QVERIFY(report.error.contains("cycle"));
        QVERIFY(put(QDir(source).filePath("versions/missing/missing.json"),R"({"id":"1.20.1"})"));
        report = VanillaConverter::importToVanilla(QDir(source).filePath("versions/AnotherCore"),temp.filePath("raw/versions/missing"));
        QVERIFY(!report.succeeded);
        QVERIFY(report.error.contains("conflicts"));
    }
};
QTEST_GUILESS_MAIN(ImportedClientProfileTest)
#include "ImportedClientProfile_test.moc"
