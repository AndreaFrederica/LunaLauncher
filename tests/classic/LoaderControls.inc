// SPDX-License-Identifier: GPL-3.0-only
#include "Application.h"
#include "Json.h"
#include "meta/CleanroomMeta.h"
#include "minecraft/Component.h"
#include "minecraft/LaunchProfile.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "modplatform/ModIndex.h"
#include "settings/INISettingsObject.h"
#include "ui/widgets/MinecraftSettingsWidget.h"
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <memory>

namespace LoaderControlsFixture {
static bool writeObject(const QString& path, const QJsonObject& object)
{
    const auto bytes = QJsonDocument(object).toJson();
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

static QJsonObject readObject(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}
} // namespace LoaderControlsFixture

void ClassicWorkflowTest::loaderControls_data()
{
    QTest::addColumn<QString>("uid");
    QTest::addColumn<QString>("label");
    QTest::addColumn<QString>("version");
    QTest::addColumn<QString>("coordinate");
    QTest::addColumn<bool>("legacy");
    QTest::addColumn<int>("major");
    const QString cleanroom = "com.cleanroommc.cleanroom", outlands = "top.outlands.outlands";
    QTest::newRow("install-cleanroom-21") << cleanroom << QString("Cleanroom") << QString("0.4.4-alpha")
                                          << QString("com.cleanroommc:cleanroom:0.4.4-alpha") << false << 21;
    QTest::newRow("install-cleanroom-25") << cleanroom << QString("Cleanroom") << QString("0.5.0-alpha")
                                          << QString("com.cleanroommc:cleanroom:0.5.0-alpha") << false << 25;
    QTest::newRow("install-outlands") << outlands << QString("Outlands") << QString("2026.12.05")
                                      << QString("top.outlands:outlands:2026.12.05") << false << 25;
    QTest::newRow("detect-cleanroom-under-forge") << cleanroom << QString("Cleanroom") << QString("0.5.0-alpha")
                                                  << QString("com.cleanroommc:cleanroom:0.5.0-alpha") << true << 25;
    QTest::newRow("detect-outlands-under-forge") << outlands << QString("Outlands") << QString("2026.11.20")
                                                 << QString("top.outlands:outlands:2026.11.20") << true << 25;
    QTest::newRow("keep-ordinary-forge") << QString("net.minecraftforge") << QString("Minecraft Forge") << QString("14.23.5.2860")
                                         << QString("net.minecraftforge:forge:1.12.2-14.23.5.2860") << true << 8;
}

void ClassicWorkflowTest::loaderControls()
{
    using namespace LoaderControlsFixture;
    QFETCH(QString, uid);
    QFETCH(QString, label);
    QFETCH(QString, version);
    QFETCH(QString, coordinate);
    QFETCH(bool, legacy);
    QFETCH(int, major);

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto root = temp.filePath("instance");
    QVERIFY(QDir().mkpath(root + "/patches"));
    const auto cfg = root + "/instance.cfg";
    const auto pack = root + "/mmc-pack.json";
    const auto patch = [&](const QString& id) { return root + "/patches/" + id + ".json"; };
    const QString forgeUid = "net.minecraftforge", gameUid = "net.minecraft";
    const bool fork = uid != forgeUid;
    const bool outlands = uid == "top.outlands.outlands";
    const QString other = outlands ? "com.cleanroommc.cleanroom" : "top.outlands.outlands";
    const auto local = temp.filePath("import.json");
    const auto originalUid = legacy ? forgeUid : uid;
    const auto originalName = legacy ? QStringLiteral("Minecraft Forge") : label;
    QJsonArray components{ QJsonObject{ { "uid", gameUid }, { "version", "1.12.2" }, { "important", true } } };
    if (legacy)
        components.append(QJsonObject{ { "uid", forgeUid }, { "version", version }, { "cachedName", originalName } });
    QVERIFY(writeObject(pack, { { "formatVersion", 1 }, { "components", components } }));
    QVERIFY(writeObject(patch(gameUid), { { "formatVersion", 1 }, { "uid", gameUid }, { "name", "Minecraft" }, { "version", "1.12.2" },
                                          { "javaVersion", QJsonObject{ { "majorVersion", 8 }, { "component", "jre-legacy" } } } }));
    // Neither legacy name gives away the fork. Outlands must win over an earlier Cleanroom library.
    QJsonArray libraries;
    if (legacy && outlands)
        libraries.append(QJsonObject{ { "name", "com.cleanroommc:cleanroom:0.4.4-alpha" } });
    libraries.append(QJsonObject{ { "name", coordinate } });
    QVERIFY(writeObject(legacy ? patch(forgeUid) : local,
                        { { "formatVersion", 1 }, { "uid", originalUid }, { "name", originalName }, { "version", version }, { "libraries", libraries } }));

    auto* global = APPLICATION->settings();
    const auto globalArgs = global->get("JvmArgs");
    const auto args = QStringLiteral("-Du01.loader=") + uid;
    const auto create = [&] { return std::make_unique<MinecraftInstance>(global, std::make_unique<INISettingsObject>(cfg), root); };
    const auto runtime = major == 21 ? QStringLiteral("java-runtime-delta") : major == 25 ? QStringLiteral("java-runtime-epsilon")
                                                                                       : QStringLiteral("jre-legacy");
    {
        auto instance = create();
        auto profile = instance->getPackProfile();
        // VersionPage::reloadPackProfile requests Online. Use its actual model's local-only entry instead.
        QVERIFY(profile && profile->ensureLoaded());
        QCOMPARE(profile->rowCount(), legacy ? 2 : 1);
        if (!legacy) {
            QSignalSpy added(profile.get(), &QAbstractItemModel::rowsInserted);
            QVERIFY(profile->installComponents({ local }));
            QCOMPARE(added.count(), 1);
            QVERIFY(QFile::exists(local));
        }
        profile->saveNow();
        QCOMPARE(profile->rowCount(), 2);
        QVERIFY(!profile->getCurrentTask());
        const auto loader = profile->getComponent(uid);
        QVERIFY(loader && loader->isKnownModloader() && loader->isCustom() && loader->isEnabled());
        QCOMPARE(profile->getComponentVersion(uid), version);
        QCOMPARE(profile->getComponentVersion(gameUid), QStringLiteral("1.12.2"));
        const auto row = profile->index(1, PackProfile::NameColumn);
        QCOMPARE(row.data().toString(), label);
        QVERIFY(profile->index(1, PackProfile::VersionColumn).data().toString().startsWith(version));
        QVERIFY(row.flags().testFlag(Qt::ItemIsUserCheckable));
        QCOMPARE(row.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        const auto disk = readObject(pack).value("components").toArray();
        QCOMPARE(disk.size(), 2);
        const auto storageUid = legacy ? forgeUid : uid;
        QCOMPARE(disk.at(1).toObject().value("uid").toString(), storageUid);
        if (legacy && fork)
            QCOMPARE(disk.at(1).toObject().value("lunaLoaderUid").toString(), uid);
        const auto installed = readObject(patch(storageUid));
        QCOMPARE(installed.value("uid").toString(), storageUid);
        QCOMPARE(installed.value("name").toString(), legacy ? originalName : label);
        QCOMPARE(installed.value("libraries").toArray(), libraries);
        QVERIFY(!Meta::Cleanroom::normalizeInstance(root)); // already normalized, or genuine Forge
        QCOMPARE(Meta::Cleanroom::isUid(uid), fork);
        if (fork) {
            QCOMPARE(Meta::Cleanroom::name(uid), label);
            QVERIFY(!profile->getComponent(forgeUid) && QFile::exists(patch(forgeUid)) == legacy);
            QVERIFY(loader->knownConflictingComponents().contains(forgeUid));
            QVERIFY(loader->knownConflictingComponents().contains(other));
            QCOMPARE(ModPlatform::getModLoaderFromString(label.toLower()), ModPlatform::Cleanroom);
        }
        const auto detected = profile->getModLoaders();
        const auto supported = profile->getSupportedModLoaders();
        QVERIFY(detected && supported);
        QCOMPARE(*detected, ModPlatform::ModLoaderTypes(fork ? ModPlatform::Cleanroom : ModPlatform::Forge));
        QVERIFY(supported->testFlag(ModPlatform::Forge));
        QCOMPARE(supported->testFlag(ModPlatform::Cleanroom), fork);
        QCOMPARE(profile->getModLoadersList().count(ModPlatform::Forge), 1);
        const auto launch = profile->getProfile();
        QVERIFY(launch);
        QCOMPARE(launch->getCompatibleJavaMajors(), QList<int>{ major });
        QCOMPARE(launch->getCompatibleJavaName(), runtime);

        // Classic uses Forge for platform compatibility, not a separate download checkbox for each fork.
        MinecraftSettingsWidget page(instance.get());
        auto* group = page.findChild<QGroupBox*>("loaderGroup");
        auto* forge = page.findChild<QCheckBox*>("forge");
        auto* fabric = page.findChild<QCheckBox*>("fabric");
        auto* java = page.findChild<QGroupBox*>("javaArgumentsGroupBox");
        auto* edit = page.findChild<QPlainTextEdit*>("jvmArgsTextBox");
        QVERIFY(group && forge && fabric && java && edit);
        QVERIFY(!group->isChecked() && forge->isChecked() && !fabric->isChecked());
        group->setChecked(true);
        forge->setChecked(false);
        fabric->setChecked(true);
        java->setChecked(true);
        edit->setPlainText(args);
        page.saveSettings();
        QVERIFY(instance->settings()->get("OverrideModDownloadLoaders").toBool());
        QCOMPARE(Json::toStringList(instance->settings()->get("ModDownloadLoaders").toString()), QStringList{ "fabric" });
        QVERIFY(profile->getModLoaders() == detected); // a search override does not replace the installed loader
        QSignalSpy changed(profile.get(), &QAbstractItemModel::dataChanged);
        QVERIFY(profile->setData(row, Qt::Unchecked, Qt::CheckStateRole));
        QCOMPARE(changed.count(), 1);
        QVERIFY(!profile->getModLoaders().has_value());
        profile->saveNow();
    }
    {
        auto instance = create();
        auto profile = instance->getPackProfile();
        QVERIFY(profile && profile->ensureLoaded());
        const auto row = profile->index(1, PackProfile::NameColumn);
        QCOMPARE(row.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QVERIFY(!profile->getSupportedModLoaders().has_value());
        const auto disabled = profile->getProfile();
        QVERIFY(disabled);
        QCOMPARE(disabled->getCompatibleJavaMajors(), QList<int>{ 8 });
        MinecraftSettingsWidget page(instance.get());
        auto* group = page.findChild<QGroupBox*>("loaderGroup");
        auto* forge = page.findChild<QCheckBox*>("forge");
        auto* fabric = page.findChild<QCheckBox*>("fabric");
        auto* edit = page.findChild<QPlainTextEdit*>("jvmArgsTextBox");
        QVERIFY(group && forge && fabric && edit);
        QVERIFY(group->isChecked() && !forge->isChecked() && fabric->isChecked());
        QVERIFY(instance->settings()->get("OverrideJavaArgs").toBool());
        QCOMPARE(edit->toPlainText(), args);
        QVERIFY(profile->setData(row, Qt::Checked, Qt::CheckStateRole));
        group->setChecked(false);
        page.loadSettings();
        QVERIFY(!group->isChecked() && forge->isChecked() && !fabric->isChecked());
        profile->saveNow();
    }
    auto reopened = create();
    auto profile = reopened->getPackProfile();
    QVERIFY(profile && profile->ensureLoaded());
    QCOMPARE(profile->rowCount(), 2);
    QVERIFY(profile->getComponent(uid) && profile->getComponent(uid)->isEnabled());
    QVERIFY(!reopened->settings()->get("OverrideModDownloadLoaders").toBool());
    QVERIFY(Json::toStringList(reopened->settings()->get("ModDownloadLoaders").toString()).isEmpty());
    QCOMPARE(reopened->settings()->get("JvmArgs").toString(), args);
    QVERIFY(profile->getProfile());
    QCOMPARE(profile->getProfile()->getCompatibleJavaMajors(), QList<int>{ major });
    QCOMPARE(global->get("JvmArgs"), globalArgs);

    const auto previousMode = global->get("OverwriteForgeUid");
    const auto restoreMode = qScopeGuard([&] { global->set("OverwriteForgeUid", previousMode); });
    for (bool overwrite : { true, false, true, false }) {
        global->set("OverwriteForgeUid", overwrite);
        auto instance = create();
        auto loaded = instance->getPackProfile();
        QVERIFY(loaded && loaded->ensureLoaded());
        QVERIFY(loaded->getComponent(uid));
        loaded->saveNow();
        const auto stored = readObject(pack).value("components").toArray().at(1).toObject();
        const auto diskUid = overwrite ? uid : forgeUid;
        QCOMPARE(stored.value("uid").toString(), diskUid);
        QCOMPARE(stored.value("lunaLoaderUid").toString(), fork && !overwrite ? uid : QString());
        QCOMPARE(readObject(patch(diskUid)).value("libraries").toArray(), libraries);
        QVERIFY(!Meta::Cleanroom::normalizeInstance(root));
    }
}
