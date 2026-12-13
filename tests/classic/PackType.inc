// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::packTypeReleaseChannels()
{
    using Channel = ModPlatform::IndexedVersionType;
    QCOMPARE(Channel::fromString("ReLeAsE").toString(), QStringLiteral("release"));
    QCOMPARE(Channel::fromString("BETA").toString(), QStringLiteral("beta"));
    QCOMPARE(Channel::fromString("aLpHa").toString(), QStringLiteral("alpha"));
    QVERIFY(!Channel::fromString("preview").isValid());
    QVERIFY(!Channel::fromString("").isValid());
    const QStringList expected{ "beta", "release", "alpha" };
    QCOMPARE(Channel::normalizeReleaseTypes({ "BeTa", "preview", "Release", "beta", "ALPHA", "RELEASE" }), expected);

    QJsonObject file{ { "filename", "example.zip" }, { "primary", true }, { "url", "https://example.invalid/example.zip" },
                      { "hashes", QJsonObject{ { "sha512", "fixture" } } } };
    QJsonObject version{ { "project_id", "project" }, { "id", "version" }, { "date_published", "2026-01-01T00:00:00Z" },
                         { "game_versions", QJsonArray{ "1.21" } }, { "loaders", QJsonArray{ "datapack" } },
                         { "name", "Example" }, { "version_number", "1.0" }, { "version_type", "BeTa" },
                         { "files", QJsonArray{ file } } };
    const auto parsed = Modrinth::loadIndexedPackVersion(version);
    QCOMPARE(parsed.version_type.toString(), QStringLiteral("beta"));
    QCOMPARE(parsed.fileName, QStringLiteral("example.zip"));
}

void ClassicWorkflowTest::packTypeProjectPages_data()
{
    using Type = ModPlatform::ResourceType;
    QTest::addColumn<QJsonObject>("fields");
    QTest::addColumn<int>("expectedType");
    QTest::addColumn<QString>("path");
    auto add = [](const char* name, QJsonObject fields, Type type, const char* path) {
        QTest::newRow(name) << fields << static_cast<int>(type) << QString::fromLatin1(path);
    };
    add("mod", { { "project_type", "mod" }, { "loaders", QJsonArray{ "fabric" } } }, Type::Mod, "mod");
    add("datapack", { { "project_type", "datapack" } }, Type::DataPack, "datapack");
    add("mixed-detail", { { "project_type", "mod" }, { "loaders", QJsonArray{ "fabric", "datapack" } } }, Type::DataPack, "datapack");
    add("mixed-hit", { { "project_id", "hit" }, { "project_type", "mod" }, { "all_project_types", QJsonArray{ "mod", "datapack" } } },
        Type::DataPack, "datapack");
    add("loaders-only", { { "loaders", QJsonArray{ "datapack" } } }, Type::DataPack, "datapack");
    add("resourcepack", { { "project_type", "resourcepack" } }, Type::ResourcePack, "resourcepack");
    add("shader", { { "project_type", "shader" } }, Type::ShaderPack, "shader");
    add("modpack", { { "project_type", "modpack" } }, Type::Modpack, "modpack");
    add("plugin", { { "project_type", "plugin" } }, Type::Plugin, "plugin");
    add("missing", {}, Type::Unknown, "mod");
    add("unknown", { { "project_type", "../other" } }, Type::Unknown, "mod");
    add("not-arrays", { { "project_type", "mod" }, { "loaders", "datapack" }, { "all_project_types", false } }, Type::Mod, "mod");
}

void ClassicWorkflowTest::packTypeProjectPages()
{
    QFETCH(QJsonObject, fields);
    QFETCH(int, expectedType);
    QFETCH(QString, path);
    fields.insert("id", "detail");
    fields.insert("title", "Example");
    fields.insert("slug", "example");
    const auto expectedId = fields.value("project_id").toString("detail");
    QCOMPARE(static_cast<int>(Modrinth::projectResourceType(fields)), expectedType);
    ModPlatform::IndexedPack pack;
    Modrinth::loadIndexedPack(pack, fields);
    QCOMPARE(pack.addonId.toString(), expectedId);
    QCOMPARE(pack.websiteUrl, QStringLiteral("https://modrinth.com/%1/example").arg(path));
    fields.remove("slug");
    Modrinth::loadIndexedPack(pack, fields);
    QVERIFY(pack.websiteUrl.isEmpty());
}
