// SPDX-License-Identifier: GPL-3.0-only
#include <QAbstractButton>
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QItemSelection>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkRequest>
#include <QPushButton>
#include <QScopeGuard>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <memory>
#include <optional>
#include <QVariant>
#include "Application.h"
#include "BuildConfig.h"
#include "InstanceList.h"
#include "ResourceDownloadTask.h"
#include "api/LauncherApi.h"
#include "cli/UserInteraction.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "minecraft/mod/MetadataHandler.h"
#include "minecraft/mod/ModFolderModel.h"
#include "minecraft/mod/tasks/GetModDependenciesTask.h"
#include "modplatform/ModApiMirror.h"
#include "net/Request.h"
#include "settings/INISettingsObject.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/ResourceUpdateDialog.h"
#include "ui/pages/instance/ModFolderPage.h"

#ifndef Q_MOC_RUN
namespace P03Fixture {
using Provider = ModPlatform::ResourceProvider;
using Kind = ModPlatform::DependencyType;
using Edge = ModPlatform::Dependency;

inline bool writeFixture(const QString& path, const QByteArray& data)
{
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
inline QByteArray readFixture(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
inline QString fixtureHash(const QByteArray& bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha512).toHex());
}
struct Interaction final : UserInteraction {
    void status(const QString&) override {}
    void deviceCode(const QString&, const QString&, int) override {}
    std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
    std::optional<int> select(const QString&, const QJsonArray&) override { return std::nullopt; }
};

// Seed the parsed metadata without a background JAR scanner racing the test.
// onParseFinished, graph traversal, prompts and on-disk renames are production code.
struct SeededMods : ModFolderModel {
    SeededMods(const QDir& path, MinecraftInstance* instance) : ModFolderModel("mods", path, instance, true, true) {}
    bool seed(const QString& name, const QString& project, QList<Edge> dependencies = {}, Provider provider = Provider::MODRINTH)
    {
        const QString leaf = name + ".jar";
        const auto path = dir().filePath(leaf);
        if (!writeFixture(path, name.toUtf8())) return false;
        auto mod = makeShared<Mod>(QFileInfo(path));
        Metadata::ModStruct meta{};
        meta.name = name;
        meta.slug = project;
        meta.filename = leaf;
        meta.project_id = project;
        meta.file_id = project + "Old";
        meta.version_number = "old";
        meta.provider = provider;
        meta.hash_format = "sha512";
        meta.hash = fixtureHash(name.toUtf8());
        meta.loaders = ModPlatform::Fabric;
        meta.dependencies = dependencies;
        mod->setMetadata(meta);
        mod->setStatus(ResourceStatus::INSTALLED);
        const int row = rowCount();
        beginInsertRows({}, row, row);
        m_resources_index.insert(mod->internal_id(), row);
        m_resources.append(mod);
        endInsertRows();
        return true;
    }
};

// Exercise real nested dialogs without depending on translated labels.
struct Answers {
    QTimer timer;
    QList<QMessageBox::StandardButton> choices;
    int seen = 0;
    bool valid = true;
    Answers()
    {
        QObject::connect(&timer, &QTimer::timeout, &timer, [this] {
            auto* modal = QApplication::activeModalWidget();
            if (modal && modal->inherits("ScrollMessageBox")) {
                ++seen;
                valid = false;
                modal->close();
                return;
            }
            auto* box = qobject_cast<QMessageBox*>(modal);
            if (!box || !box->isVisible()) return;
            ++seen;
            valid &= !choices.isEmpty() && box->icon() == QMessageBox::Warning && box->button(QMessageBox::Yes) &&
                     box->button(QMessageBox::No) && box->defaultButton() == box->button(QMessageBox::No);
            const auto choice = choices.isEmpty() ? QMessageBox::No : choices.takeFirst();
            if (auto* button = box->button(choice)) button->click();
            else { valid = false; box->reject(); }
        });
        timer.start(10);
    }
};

// Inspect the actual proxies attached to a queued download. No CDN request is sent.
struct RequestProbe : Net::Request {
    static const auto& proxies(const Net::Request& request) { return request.*(&RequestProbe::m_headerProxies); }
};
inline QJsonObject downloadMeta(Task* task)
{
    for (auto* job : task->getSubTasks()) {
        for (auto* action : job->getSubTasks()) {
            auto* request = dynamic_cast<Net::Request*>(action);
            if (!request) continue;
            QNetworkRequest cdn(QUrl(QStringLiteral("https://%1/p03.jar").arg(BuildConfig.MODRINTH_DOWNLOAD_HOST)));
            for (const auto& proxy : RequestProbe::proxies(*request)) proxy->writeHeaders(cdn);
            return QJsonDocument::fromJson(cdn.rawHeader("modrinth-download-meta")).object();
        }
    }
    return {};
}
} // namespace P03Fixture
#endif

void ClassicWorkflowTest::resourceRunningPrompts()
{
    using namespace P03Fixture;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    MinecraftInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    auto profile = instance.getPackProfile();
    QVERIFY(profile);
    profile->buildingFromScratch();
    profile->setComponentVersion("net.minecraft", "1.21.1", true);
    profile->setComponentVersion("net.fabricmc.fabric-loader", "0.16.10");
    QCOMPARE(profile->getComponentVersion("net.minecraft"), QStringLiteral("1.21.1"));
    QVERIFY(profile->getModLoadersList().contains(ModPlatform::Fabric));
    SeededMods model(QDir(root.filePath("mods")), &instance);
    QVERIFY(model.seed("Parent", "parent", { { "lib", Kind::Required, {} }, { "lib", Kind::Required, {} }, { "other", Kind::Optional, {} } }));
    QVERIFY(model.seed("Library", "lib", { { "base", Kind::Required, {} } }));
    QVERIFY(model.seed("Base", "base"));
    QVERIFY(model.seed("Other", "other"));
    QVERIFY(model.seed("Foreign", "foreign", { { "base", Kind::Required, {} } }, Provider::FLAME));
    model.parseFinished();
    QCOMPARE(model.requiresList(model.at(0).mod_id()), QStringList{ "Library" });
    QCOMPARE(model.requiredByList(model.at(2).mod_id()), QStringList{ "Library" });
    const auto parent = model.index(0, 0), base = model.index(2, 0), other = model.index(3, 0);
    const auto affected = model.getAffectedMods({ base }, EnableAction::DISABLE);
    QCOMPARE(affected.size(), 2);
    QVERIFY(affected.contains(parent) && affected.contains(model.index(1, 0)));
    const auto file = [&](const QString& name) { return model.dir().filePath(name + ".jar"); };
    const auto old = APPLICATION->settings()->get("ModMetadataDisabled");
    const auto restore = qScopeGuard([&] { instance.setRunning(false); APPLICATION->settings()->set("ModMetadataDisabled", old); });
    APPLICATION->settings()->set("ModMetadataDisabled", false);
    ModFolderPage page(&instance, &model);
    Answers answers;
    instance.setRunning(true);
    // Dependency consent alone must not bypass the separate running-game warning.
    answers.choices = { QMessageBox::Yes, QMessageBox::No };
    QVERIFY(!model.setResourceEnabled({ base }, EnableAction::DISABLE));
    QCOMPARE(answers.seen, 2);
    for (int i = 0; i < 5; ++i) QVERIFY(model.at(i).enabled());
    answers.choices = { QMessageBox::Yes, QMessageBox::Yes };
    QVERIFY(model.setResourceEnabled({ base }, EnableAction::DISABLE));
    QCOMPARE(answers.seen, 4);
    for (const auto& name : { QStringLiteral("Base"), QStringLiteral("Library"), QStringLiteral("Parent") }) {
        QVERIFY(!QFileInfo::exists(file(name)));
        QCOMPARE(readFixture(file(name) + ".disabled"), name.toUtf8());
    }
    QVERIFY(model.at(3).enabled() && model.at(4).enabled());
    QCOMPARE(model.getAffectedMods({ parent }, EnableAction::ENABLE).size(), 2);
    answers.choices = { QMessageBox::Yes, QMessageBox::Yes };
    QVERIFY(model.setResourceEnabled({ parent }, EnableAction::ENABLE));
    QCOMPARE(answers.seen, 6);
    for (int i = 0; i < 5; ++i) QVERIFY(model.at(i).enabled());
    answers.choices = { QMessageBox::No };
    QVERIFY(QMetaObject::invokeMethod(&page, "updateMods", Qt::DirectConnection));
    QCOMPARE(answers.seen, 7);
    const QItemSelection selection(other, other);
    answers.choices = { QMessageBox::No };
    QVERIFY(QMetaObject::invokeMethod(&page, "removeItems", Qt::DirectConnection, Q_ARG(QItemSelection, selection)));
    QCOMPARE(answers.seen, 8);
    QCOMPARE(readFixture(file("Other")), QByteArray("Other"));
    instance.setRunning(false);
    QVERIFY(model.setResourceEnabled({ other }, EnableAction::DISABLE));
    QCOMPARE(readFixture(file("Other") + ".disabled"), QByteArray("Other"));
    QCOMPARE(answers.seen, 8);
    QVERIFY(answers.valid && answers.choices.isEmpty());
}

#ifndef Q_MOC_RUN
namespace P03Fixture {
// An isolated Modrinth catalog for both Classic and LauncherApi. URL paths are
// deliberately distinct from project names, version labels and local file IDs.
struct Catalog : QTcpServer {
    SettingsObject* settings = APPLICATION->settings();
    const shared_qobject_ptr<QNetworkAccessManager> network = APPLICATION->network();
    const QNetworkProxy previous = network->proxy();
    QMap<QString, QVariant> saved;
    QString base;
    QStringList requests;
    bool valid = true;
    bool zip = false;
    Catalog()
    {
        setProxy(QNetworkProxy::NoProxy);
        if (!listen(QHostAddress::LocalHost)) return;
        base = QStringLiteral("http://127.0.0.1:%1/v2").arg(serverPort());
        const auto set = [&](const QString& key, const QVariant& value) {
            saved.insert(key, settings->get(key));
            settings->set(key, value);
        };
        set("DownloadBackend", 0);
        set("NetworkRetryLimit", 0);
        set("NumberOfManualRetries", 0);
        set("ModDependenciesDisabled", false);
        set("ModMetadataDisabled", false);
        set("ModrinthMirror", int(ModApiMirror::Custom));
        set("ModrinthMirrorURL", base);
        network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", serverPort()));
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (auto* socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, bytes = QByteArray{}]() mutable {
                    bytes += socket->readAll();
                    const auto end = bytes.indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const auto headers = bytes.left(end).split('\n');
                    int length = 0;
                    for (const auto& h : headers) {
                        const auto lower = h.toLower();
                        if (lower.startsWith("content-length:")) length = h.mid(15).trimmed().toInt();
                        if (lower.startsWith("authorization:") || lower.startsWith("modrinth-download-meta:")) valid = false;
                    }
                    if (bytes.size() - end - 4 < length) return;
                    const auto line = headers.first().split(' ');
                    const auto url = QUrl::fromEncoded(line.value(1));
                    const QString path = url.path();
                    requests << path;
                    QByteArray payload;
                    const bool local = url.isRelative() || (url.scheme() == "http" && url.host() == "127.0.0.1" && url.port() == serverPort());
                    if (local && line.value(0) == "POST" && path == "/v2/version_files/update") {
                        const auto post = QJsonDocument::fromJson(bytes.mid(end + 4, length)).object();
                        valid &= post.value("hashes").toArray() == QJsonArray{ fixtureHash("Parent") } &&
                                 post.value("game_versions").toArray().contains("1.21.1") && post.value("loaders").toArray().contains("fabric");
                        payload = QJsonDocument(QJsonObject{ { fixtureHash("Parent"), version("parent") } }).toJson();
                    } else if (local && line.value(0) == "GET") {
                        for (const QString& project : QStringList{ "parent", "library", "leaf", "visual" }) {
                            const auto projectPath = "/v2/project/" + project;
                            if (path == projectPath) {
                                payload = QJsonDocument(QJsonObject{ { "id", project }, { "title", project }, { "slug", project },
                                                                     { "project_type", "mod" }, { "client_side", "required" } }).toJson();
                            } else if (path == projectPath + "/version") {
                                QJsonArray versions{ version(project) };
                                if (project == "library") {
                                    auto wrong = version(project);
                                    wrong.insert("id", "wrongLoader");
                                    wrong.insert("loaders", QJsonArray{ "forge" });
                                    wrong.insert("date_published", "2026-01-01T00:00:00Z");
                                    versions.prepend(wrong);
                                }
                                payload = QJsonDocument(versions).toJson();
                            } else if (path == "/v2/version/" + project + "V2") {
                                payload = QJsonDocument(version(project)).toJson();
                            } else if (path == "/v2/files/" + filename(project)) {
                                payload = content(project);
                            }
                        }
                    }
                    valid &= !payload.isEmpty();
                    socket->write(payload.isEmpty() ? "HTTP/1.1 404 Not Found\r\n" : "HTTP/1.1 200 OK\r\n");
                    socket->write("Connection: close\r\nContent-Length: " + QByteArray::number(payload.size()) + "\r\n\r\n" + payload);
                    socket->disconnectFromHost();
                });
            }
        });
    }
    ~Catalog() override
    {
        for (auto it = saved.cbegin(); it != saved.cend(); ++it) settings->set(it.key(), it.value());
        network->setProxy(previous);
    }
    QString filename(const QString& project) const { return project + (zip ? "-new.zip" : "-new.jar"); }
    QByteArray content(const QString& project) const { return "fixture:" + project.toUtf8(); }
    QJsonObject version(const QString& project) const
    {
        QJsonArray deps;
        if (project == "parent") {
            const QJsonObject required{ { "project_id", "library" }, { "dependency_type", "required" } };
            deps = { required, required, QJsonObject{ { "project_id", "ignored" }, { "dependency_type", "optional" } },
                     QJsonObject{ { "project_id", "embedded" }, { "dependency_type", "embedded" } } };
        } else if (project == "library") {
            // Pin by version only: resolve its project before binding the parent.
            deps = { QJsonObject{ { "version_id", "leafV2" }, { "dependency_type", "required" } } };
        }
        const QJsonObject file{ { "primary", true }, { "filename", filename(project) }, { "url", base + "/files/" + filename(project) },
                                { "hashes", QJsonObject{ { "sha512", fixtureHash(content(project)) } } } };
        return { { "id", project + "V2" }, { "project_id", project }, { "name", "Display 2" }, { "version_number", "2.0" },
                 { "version_type", "release" }, { "date_published", "2025-01-01T00:00:00Z" }, { "game_versions", QJsonArray{ "1.21.1" } },
                 { "loaders", QJsonArray{ "fabric" } }, { "files", QJsonArray{ file } }, { "dependencies", deps } };
    }
};
} // namespace P03Fixture
#endif

void ClassicWorkflowTest::resourceDependencyBindings()
{
    using namespace P03Fixture;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    SeededMods model(QDir(root.path()), nullptr);
    using Dep = GetModDependenciesTask::PackDependency;
    const auto item = [](const QString& name, const QString& id, const QVariant& file, Provider provider, QList<Edge> deps) {
        auto pack = std::make_shared<ModPlatform::IndexedPack>();
        pack->name = name;
        pack->addonId = id;
        pack->provider = provider;
        ModPlatform::IndexedVersion v{};
        v.addonId = id;
        v.fileId = file;
        v.dependencies = deps;
        return std::make_shared<Dep>(pack, v);
    };
    const Edge required{ "shared", Kind::Required, {} };
    const auto a = item("Same", "a", "fileA", Provider::MODRINTH, { required, required });
    const auto b = item("Same", "b", "fileB", Provider::MODRINTH, { { "", Kind::Required, "sharedFile" } });
    const auto ignored = item("Other", "c", "fileC", Provider::MODRINTH, { { "shared", Kind::Optional, {} } });
    const auto foreign = item("Other provider", "d", 101, Provider::FLAME, { required, { "flameChild", Kind::Required, {} } });
    const auto shared = item("Shared", "shared", "sharedFile", Provider::MODRINTH, {});
    const auto flame = item("Flame", "flameChild", 202, Provider::FLAME, {});
    // No game version: inspect the graph without initiating provider lookups.
    GetModDependenciesTask graph(nullptr, &model, { a, b, ignored, foreign, shared, flame });
    const auto info = graph.getExtraInfo();
    QCOMPARE(info.value("shared").required_by, (QStringList{ "Same", "Same" }));
    QCOMPARE(info.value("shared").required_by_ids, (QStringList{ "fileA", "fileB" }));
    QCOMPARE(info.value("flameChild").required_by_ids, QStringList{ "101" });
    QVERIFY(info.value("a").required_by_ids.isEmpty());
    b->version.fileId = QVariant();
    QCOMPARE(graph.getExtraInfo().value("shared").required_by_ids, (QStringList{ "fileA", "" }));
}

void ClassicWorkflowTest::resourceDependencyUpdate()
{
    using namespace P03Fixture;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    Catalog catalog;
    QVERIFY(catalog.isListening());
    QCOMPARE(ModApiMirror::modrinthBaseUrl(), catalog.base);
    MinecraftInstance instance(APPLICATION->settings(), std::make_unique<INISettingsObject>(root.filePath("instance.cfg")), root.path());
    const auto profile = instance.getPackProfile();
    QVERIFY(profile);
    profile->buildingFromScratch();
    profile->setComponentVersion("net.minecraft", "1.21.1", true);
    profile->setComponentVersion("net.fabricmc.fabric-loader", "0.16.10");
    QCOMPARE(profile->getComponentVersion("net.minecraft"), QStringLiteral("1.21.1"));
    QVERIFY(profile->getModLoadersList().contains(ModPlatform::Fabric));
    SeededMods model(QDir(root.filePath("mods")), &instance);
    QVERIFY(model.seed("Parent", "parent"));
    QList<Resource*> candidates{ &model.at(0) };
    Answers unexpected;
    ResourceUpdateDialog dialog(nullptr, &instance, &model, candidates, true, { ModPlatform::Fabric });
    dialog.checkCandidates(QStringList{ "release" });
    QVERIFY2(catalog.valid, qPrintable(catalog.requests.join(',')));
    QCOMPARE(unexpected.seen, 0);
    QVERIFY(!dialog.aborted() && !dialog.noUpdates());
    QCOMPARE(catalog.requests.count("/v2/version_files/update"), 1);
    QCOMPARE(catalog.requests.count("/v2/project/library/version"), 1);
    QCOMPARE(catalog.requests.count("/v2/project/library"), 1);
    QCOMPARE(catalog.requests.count("/v2/version/leafV2"), 1);
    QCOMPARE(catalog.requests.count("/v2/project/leaf"), 1);
    auto* tree = dialog.findChild<QTreeWidget*>("modTreeWidget");
    QVERIFY(tree);
    QCOMPARE(tree->topLevelItemCount(), 3);
    tree->sortItems(0, Qt::DescendingOrder);
    const QMap<QString, QString> parents{ { "parent", {} }, { "library", "parentV2" }, { "leaf", "libraryV2" } };
    QSet<QString> seen;
    for (int row = 0; row < tree->topLevelItemCount(); ++row) {
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            tree->topLevelItem(i)->setCheckState(0, i == row ? Qt::Checked : Qt::Unchecked);
        const auto selected = dialog.getTasks();
        QCOMPARE(selected.size(), 1);
        auto* task = dynamic_cast<ResourceDownloadTask*>(selected.first().get());
        QVERIFY(task);
        const QString project = task->getPack()->addonId.toString();
        QVERIFY(parents.contains(project) && !seen.contains(project));
        seen.insert(project);
        QCOMPARE(task->getVersionID().toString(), project + "V2");
        auto* item = tree->topLevelItem(row);
        QCOMPARE(item->text(0), task->getName());
        const auto meta = downloadMeta(task);
        QCOMPARE(meta.value("game_version").toString(), QStringLiteral("1.21.1"));
        QCOMPARE(meta.value("loader").toString(), QStringLiteral("fabric"));
        if (project == "parent") {
            QCOMPARE(meta.value("reason").toString(), QStringLiteral("update"));
            QVERIFY(!meta.contains("dependent_on"));
        } else {
            const QString parentName = project == "library" ? "Parent" : "library";
            int references = 0;
            for (int j = 0; j < item->childCount(); ++j)
                if (item->child(j)->data(0, Qt::UserRole).toString() == parentName) ++references;
            QCOMPARE(references, 1);
            QCOMPARE(meta.value("reason").toString(), QStringLiteral("dependency"));
            QCOMPARE(meta.value("dependent_on").toString(), parents.value(project));
        }
        task->start();
        QTRY_VERIFY_WITH_TIMEOUT(task->isFinished(), 8000);
        QVERIFY2(task->wasSuccessful(), qPrintable(task->failReason()));
        QCOMPARE(readFixture(model.dir().filePath(catalog.filename(project))), catalog.content(project));
        QCOMPARE(catalog.requests.count("/v2/files/" + catalog.filename(project)), 1);
    }
    QCOMPARE(seen.size(), 3);
    QCOMPARE(catalog.requests.size(), 8);
    QVERIFY(catalog.valid);
}

void ClassicWorkflowTest::resourceRunningApi()
{
    using namespace P03Fixture;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    Catalog catalog;
    QVERIFY(catalog.isListening());
    QCOMPARE(ModApiMirror::modrinthBaseUrl(), catalog.base);
    const QString id = "P03Running";
    const QString store = root.filePath("instances");
    const QDir dir(QDir(store).filePath(id));
    QVERIFY(writeFixture(dir.filePath("instance.cfg"), "[General]\nInstanceType=OneSix\nname=P03Running\n"));
    QVERIFY(writeFixture(dir.filePath("mmc-pack.json"), R"({"formatVersion":1,"components":[{"uid":"net.minecraft","version":"1.21.1"}]})"));
    auto* instances = APPLICATION->instances();
    const auto previous = instances->instanceDirectories();
    const auto restore = qScopeGuard([&] {
        if (auto* current = instances->getInstanceById(id)) current->setRunning(false);
        instances->setPrismStores(previous);
    });
    instances->setPrismStores({ store });
    auto* instance = dynamic_cast<MinecraftInstance*>(instances->getInstanceById(id));
    QVERIFY(instance);
    auto mods = instance->loaderModList();
    QVERIFY(mods && mods->dir().mkpath("."));
    const QString source = root.filePath("local.jar");
    const QString target = mods->dir().filePath("local.jar");
    QVERIFY(writeFixture(source, "unchanged"));
    LauncherApi api;
    P03Fixture::Interaction interaction;
    const auto call = [&](const QString& op, QJsonObject args = {}) {
        args.insert("instance", id);
        if (!args.contains("kind")) args.insert("kind", "mods");
        return api.execute("resource." + op, args, interaction);
    };
    // Use the exact same valid inputs on both sides of each state transition.
    const auto gated = [&](const QString& op, const QJsonObject& args, const QString& prior) {
        instance->setRunning(true);
        const auto denied = call(op, args);
        QVERIFY2(!denied.value("ok").toBool(true), qPrintable(op));
        QCOMPARE(denied.value("exitCode").toInt(), 2);
        QVERIFY(!denied.value("error").toString().isEmpty());
        if (!prior.isEmpty()) QCOMPARE(readFixture(prior), QByteArray("unchanged"));
        QCOMPARE(QFileInfo::exists(target), prior == target);
        QCOMPARE(QFileInfo::exists(target + ".disabled"), prior == target + ".disabled");
        instance->setRunning(false);
        const auto allowed = call(op, args);
        QVERIFY2(allowed.value("ok").toBool(), QJsonDocument(allowed).toJson().constData());
    };
    gated("install", { { "source", source } }, {});
    if (QTest::currentTestFailed()) return;
    QCOMPARE(readFixture(target), QByteArray("unchanged"));
    gated("update", {}, target);
    if (QTest::currentTestFailed()) return;
    instance->setRunning(true);
    const auto listed = call("list");
    QVERIFY(listed.value("ok").toBool());
    QCOMPARE(listed.value("data").toArray().size(), 1);
    gated("disable", { { "resource", "local.jar" } }, target);
    if (QTest::currentTestFailed()) return;
    QCOMPARE(readFixture(target + ".disabled"), QByteArray("unchanged"));
    gated("enable", { { "resource", "local.jar.disabled" } }, target + ".disabled");
    if (QTest::currentTestFailed()) return;
    QCOMPARE(readFixture(target), QByteArray("unchanged"));
    gated("remove", { { "resource", "local.jar" }, { "confirm", true } }, target);
    if (QTest::currentTestFailed()) return;
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(catalog.requests.isEmpty());

    // Provider installs distinguish mods from reloadable visual resources. A
    // rejected mod may fetch its manifest, but must never fetch the payload.
    instance->setRunning(true);
    const QJsonObject remote{ { "provider", "modrinth" }, { "projectId", "visual" }, { "versionId", "visualV2" },
                              { "minecraftVersion", "1.21.1" } };
    const auto blocked = call("install-version", remote);
    QVERIFY(!blocked.value("ok").toBool(true));
    QCOMPARE(blocked.value("exitCode").toInt(), 2);
    QCOMPARE(catalog.requests, (QStringList{ "/v2/project/visual", "/v2/project/visual/version" }));
    QVERIFY(!QFileInfo::exists(mods->dir().filePath(catalog.filename("visual"))));
    for (const QString& kind : QStringList{ "resourcepacks", "shaderpacks", "mods" }) {
        const bool visual = kind != "mods";
        instance->setRunning(visual);
        catalog.zip = visual;
        auto args = remote;
        args.insert("kind", kind);
        const auto result = call("install-version", args);
        QVERIFY2(result.value("ok").toBool(), QJsonDocument(result).toJson().constData());
        const auto data = result.value("data").toObject();
        QCOMPARE(!data.value("warning").toString().isEmpty(), visual);
        QCOMPARE(data.value("versionId").toString(), QStringLiteral("visualV2"));
        const auto path = data.value("path").toString();
        QCOMPARE(QFileInfo(path).dir().dirName(), kind);
        QCOMPARE(readFixture(path), catalog.content("visual"));
    }
    QCOMPARE(catalog.requests.count("/v2/files/visual-new.zip"), 2);
    QCOMPARE(catalog.requests.count("/v2/files/visual-new.jar"), 1);
    QVERIFY(catalog.valid);
    for (const auto& model : instance->resourceLists()) {
        if (model) QTRY_VERIFY_WITH_TIMEOUT(!model->isUpdating() && !model->hasPendingParseTasks(), 5000);
    }
}
