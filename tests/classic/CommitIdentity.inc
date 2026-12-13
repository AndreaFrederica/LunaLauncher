// SPDX-License-Identifier: GPL-3.0-only
#include "archive/ExportToZipTask.h"
#include "api/LauncherApiObjects.h"

void ClassicWorkflowTest::committedInstanceIdentity()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    InstanceList model(APPLICATION->settings(), t.dest);
    model.loadList();
    struct Pending final : InstanceTask {
        void executeTask() override {}
    } first, second;
    first.setName("Twin");
    second.setName("Twin");
    for (const auto& path : { t.stage, t.outside })
        QVERIFY(t.put(path + "/instance.cfg", "[General]\nInstanceType=OneSix\nname=Twin\n"));
    QVERIFY(!model.commitStagedInstance(t.stage, first, {}, first, QString()));
    QVERIFY(first.committedInstanceId().isEmpty());
    QVERIFY(model.commitStagedInstance(t.outside, second, {}, second));
    QVERIFY(model.commitStagedInstance(t.stage, first, {}, first));
    model.loadList();
    QCOMPARE(first.committedInstanceId(), QString("Twin(1)"));
    QCOMPARE(second.committedInstanceId(), QString("Twin"));
    QVERIFY(model.getInstanceById(first.committedInstanceId()));
    auto* original = model.getInstanceById(second.committedInstanceId());
    QVERIFY(original);
    const auto uuid = original->uuid();
    QCOMPARE(uuid.size(), 32);
    QVERIFY(uuid != model.getInstanceById(first.committedInstanceId())->uuid());
    QCOMPARE(model.getInstanceByIdOrUuid("Twin"), original);
    QCOMPARE(model.getInstanceByIdOrUuid(uuid), original);
    QVERIFY(!model.getInstanceByIdOrUuid(QString()));
    using LauncherApiModel::InstanceObject;
    const auto reference = QStringLiteral("uuid:") + uuid;
    QCOMPARE(InstanceObject::referenceFor(original), reference);
    QVERIFY(InstanceObject::referenceFor(nullptr).isEmpty());
    auto standard = uuid.toUpper();
    for (int offset : { 20, 16, 12, 8 })
        standard.insert(offset, QLatin1Char('-'));
    QCOMPARE(model.getInstanceByIdOrUuid(reference), original);
    QCOMPARE(model.getInstanceByIdOrUuid("uuid:" + standard), original);
    QCOMPARE(model.getInstanceByIdOrUuid(standard), original);
    for (const auto& invalid : QStringList{ "uuid:", "uuid:Twin", "uuid:{" + standard + "}", "uuid: " + uuid,
                                            reference + "\n", "uuid:" + standard + "extra", "uuid:" + reference })
        QVERIFY(!model.getInstanceByIdOrUuid(invalid));

    // A literal directory ID shadows a bare UUID, but never a prefixed one.
    {
        const auto root = t.base + "/api-store";
        const auto unknown = QStringLiteral("uuid:11111111111111111111111111111111");
        QVERIFY(t.put(root + "/Owner/instance.cfg", "[General]\nConfigVersion=1.3\nInstanceType=OneSix\nname=Owner name\nuuid=" + uuid.toUtf8() + "\n"));
        QVERIFY(t.put(root + "/Owner/mmc-pack.json", R"({"formatVersion":1,"components":[]})"));
        QVERIFY(t.put(root + "/" + uuid + "/instance.cfg", "[General]\nInstanceType=OneSix\nname=uuid:bad\n"));
        QVERIFY(t.put(root + "/Other/instance.cfg", "[General]\nInstanceType=OneSix\nname=" + unknown.toUtf8() + "\n"));
        auto* list = APPLICATION->instances();
        const auto previous = list->instanceDirectories();
        auto restore = qScopeGuard([&] { list->setPrismStores(previous); });
        list->setPrismStores({ root });
        auto* owner = list->getInstanceById("Owner");
        auto* shadow = list->getInstanceById(uuid);
        QVERIFY(owner && shadow && list->getInstanceById("Other"));
        QCOMPARE(InstanceObject::resolve(uuid).get(), shadow);
        QCOMPARE(InstanceObject::resolve(reference).get(), owner);
        QCOMPARE(InstanceObject::resolve("uuid:" + standard).get(), owner);
        QCOMPARE(InstanceObject::resolve("owner NAME").get(), owner);
        QCOMPARE(shadow->name(), QStringLiteral("uuid:bad"));
        QCOMPARE(list->getInstanceById("Other")->name(), unknown);
        QVERIFY(!InstanceObject::resolve("uuid:bad"));
        QVERIFY(!InstanceObject::resolve(unknown));
        const auto snapshot = InstanceObject(owner).snapshot();
        QCOMPARE(snapshot.value("id").toString(), QStringLiteral("Owner"));
        QCOMPARE(snapshot.value("uuid").toString(), uuid);
        QCOMPARE(snapshot.value("reference").toString(), reference);
    }
    const auto config = original->instanceRoot() + "/instance.cfg";
    const auto bytes = t.read(config);
    QVERIFY(bytes.contains(uuid.toUtf8()));

    // Manual copy while the owner is live; do not let the copy steal its shortcut.
    const auto copy = t.dest + "/Copy/instance.cfg";
    QVERIFY(t.put(copy, bytes));
    model.loadList();
    auto* clone = model.getInstanceById("Copy");
    QVERIFY(clone && !clone->uuid().isEmpty() && clone->uuid() != uuid);
    QCOMPARE(model.getInstanceByIdOrUuid(uuid), original);
    QCOMPARE(t.read(config), bytes);
    const auto cloneUuid = clone->uuid();
    QVERIFY(t.read(copy).contains(cloneUuid.toUtf8()));

    // Copy/import must reset even when the original is not loaded in a model.
    const auto staged = t.base + "/staged/instance.cfg";
    QVERIFY(t.put(staged, bytes));
    INISettingsObject settings(staged);
    QVERIFY(settings.resetCopiedIdentity());
    QVERIFY(!settings.instanceUuid().isEmpty() && settings.instanceUuid() != uuid);
    QVERIFY(t.read(staged).contains(settings.instanceUuid().toUtf8()));

    QVERIFY(t.put(t.base + "/staged/marker", "updated"));
    QVERIFY(InstanceOverlay::apply(original->instanceRoot(), t.base + "/staged", {}));
    QCOMPARE(t.read(config), bytes);
    QCOMPARE(t.read(original->instanceRoot() + "/marker"), QByteArray("updated"));

    const auto sidecar = original->instanceRoot() + "/versions/A/luna.settings.json";
    const auto sidecarBytes = QJsonDocument(QJsonObject{
        { "settings", QJsonObject{ { "uuid", uuid }, { "shortcuts", "private" }, { "name", "A" } } },
        { "lunaChanges", QJsonObject{ { "loader", true } } } }).toJson();
    QVERIFY(t.put(sidecar, sidecarBytes));
    const auto output = t.base + "/export.zip";
    MMCZip::ExportToZipTask archive(output, original->instanceRoot(), QFileInfoList{ QFileInfo(config), QFileInfo(sidecar) });
    archive.omitInstanceIdentity();
    archive.start();
    QTRY_VERIFY_WITH_TIMEOUT(archive.isFinished(), 10000);
    QVERIFY2(archive.wasSuccessful(), qPrintable(archive.failReason()));
    MMCZip::ArchiveReader reader(output);
    auto exported = reader.goToFile("instance.cfg");
    QVERIFY(exported);
    const auto portable = exported->readAll();
    QVERIFY(portable.contains("name=Twin") && !portable.contains(uuid.toUtf8()));
    QCOMPARE(t.read(config), bytes);
    auto json = reader.goToFile("versions/A/luna.settings.json");
    QVERIFY(json);
    const auto clean = QJsonDocument::fromJson(json->readAll()).object();
    QCOMPARE(clean.value("settings").toObject(), QJsonObject({ { "name", "A" } }));
    QVERIFY(clean.value("lunaChanges").toObject().value("loader").toBool());
    QCOMPARE(t.read(sidecar), sidecarBytes);

    const auto movedRoot = t.base + "/second-store";
    QVERIFY(QDir().mkpath(movedRoot));
    QVERIFY(QDir().rename(original->instanceRoot(), movedRoot + "/Moved"));
    model.setPrismStores({ t.dest, movedRoot });
    QVERIFY(!model.getInstanceById("Twin"));
    auto* moved = model.getInstanceById("Moved");
    QVERIFY(moved);
    QCOMPARE(model.getInstanceByIdOrUuid(uuid), moved);
    QCOMPARE(model.getInstanceByIdOrUuid(cloneUuid), clone);

    // Two offline copies have no trustworthy owner. Never resolve by scan order.
    QVERIFY(t.put(movedRoot + "/Offline/instance.cfg", bytes));
    InstanceList cold(APPLICATION->settings(), movedRoot);
    cold.loadList();
    QVERIFY(!cold.getInstanceByIdOrUuid(uuid));
    QVERIFY(!cold.getInstanceByIdOrUuid(reference));
    QVERIFY(cold.getInstanceById("Moved"));
    QCOMPARE(InstanceObject::referenceFor(cold.getInstanceById("Moved")), QStringLiteral("Moved"));
    QVERIFY(cold.getInstanceByIdOrUuid("Moved") && cold.getInstanceByIdOrUuid("Offline"));

    const auto shared = t.base + "/shared";
    for (const auto& version : QStringList{ "A", "B" }) {
        const auto root = shared + "/versions/" + version;
        QVERIFY(t.put(root + "/" + version + ".json", QJsonDocument(QJsonObject{ { "id", version } }).toJson()));
        QVERIFY(t.put(root + "/luna.settings.json", R"({"settings":{"VanillaGameDirectoryMode":"shared"}})"));
    }
    InstanceList vanilla(APPLICATION->settings(), t.base + "/empty");
    vanilla.setVanillaStores({ { "vanilla", shared } });
    vanilla.loadList();
    QCOMPARE(vanilla.count(), 2);
    QVERIFY(vanilla.at(0)->uuid() != vanilla.at(1)->uuid());
    for (int i = 0; i < vanilla.count(); ++i) {
        auto* profile = vanilla.at(i);
        QVERIFY(!profile->uuid().isEmpty());
        QCOMPARE(vanilla.getInstanceByIdOrUuid(profile->uuid()), profile);
        QVERIFY(t.read(profile->instanceRoot() + "/luna.settings.json").contains(profile->uuid().toUtf8()));
    }
    QVERIFY(!QFileInfo::exists(shared + "/luna.settings.json"));
}
