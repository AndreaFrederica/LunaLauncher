// SPDX-License-Identifier: GPL-3.0-only
#include "InstanceOverlay.h"
#include "InstanceTask.h"
#include "cli/ScopedUserInteraction.h"
#include "minecraft/MinecraftInstance.h"
#include "settings/INIFile.h"
#include "settings/INISettingsObject.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

namespace OverlayFixture {
struct Tree {
    QTemporaryDir temp;
    QString base = QFileInfo(temp.path()).canonicalFilePath();
    QString dest = base + "/instance";
    QString stage = base + "/stage";
    QString outside = base + "/instance-other";

    bool init() const
    {
        return temp.isValid() && !base.isEmpty() && QDir().mkdir(dest) && QDir().mkdir(stage) && QDir().mkdir(outside);
    }

    static bool put(const QString& path, const QByteArray& bytes)
    {
        QFile file(path);
        return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
    }

    static QByteArray read(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }

    bool clean() const
    {
        return QDir(dest).entryList({ ".luna-overlay-*" }, QDir::AllEntries | QDir::Hidden | QDir::System).isEmpty();
    }
};

static void checkSaveProtection()
{
    for (const auto& prefix : QStringList{ "minecraft/saves/", ".minecraft/saves/", "saves/" }) {
        Tree t;
        QVERIFY(t.init());
        const auto kept = prefix + "Keep";
        const auto changed = prefix + "Change";
        const auto old = t.dest + '/' + kept + "/old.dat";
        const auto obsolete = t.dest + '/' + changed + "/old.dat";
        const auto deletedOnly = t.dest + '/' + prefix + "OldOnly/level.dat";
        QVERIFY(t.put(old, "keep-old"));
        QVERIFY(t.put(obsolete, "remove"));
        QVERIFY(t.put(deletedOnly, "keep-world"));
        for (const auto& world : { kept, changed }) {
            QVERIFY(t.put(t.dest + '/' + world + "/level.dat", "player"));
            QVERIFY(t.put(t.stage + '/' + world + "/level.dat", "pack"));
            QVERIFY(t.put(t.stage + '/' + world + "/region/new.mca", "new-region"));
        }
        QVERIFY(t.put(t.stage + '/' + prefix + "New/level.dat", "new-world"));
        QVERIFY(t.put(t.stage + "/config/options", "updated"));
        const QStringList removals{ old, old, obsolete, deletedOnly };
        const auto conflicts = InstanceOverlay::saveConflicts(t.dest, t.stage, removals);
        QCOMPARE(conflicts, (QStringList{ changed, kept, prefix + "OldOnly" }));
        // Appeared after prompting. A grant for Change must not cover this world.
        QVERIFY(t.put(t.dest + '/' + prefix + "Late/level.dat", "late-player"));
        QVERIFY(t.put(t.stage + '/' + prefix + "Late/level.dat", "late-pack"));
        QVERIFY(InstanceOverlay::apply(t.dest, t.stage, removals, { changed }));
        QCOMPARE(t.read(old), QByteArray("keep-old"));
        QCOMPARE(t.read(deletedOnly), QByteArray("keep-world"));
        QCOMPARE(t.read(t.dest + '/' + kept + "/level.dat"), QByteArray("player"));
        QVERIFY(!QFileInfo::exists(t.dest + '/' + kept + "/region/new.mca"));
        QCOMPARE(t.read(t.dest + '/' + changed + "/level.dat"), QByteArray("pack"));
        QCOMPARE(t.read(t.dest + '/' + changed + "/region/new.mca"), QByteArray("new-region"));
        QVERIFY(!QFileInfo::exists(obsolete));
        QCOMPARE(t.read(t.dest + '/' + prefix + "New/level.dat"), QByteArray("new-world"));
        QCOMPARE(t.read(t.dest + '/' + prefix + "Late/level.dat"), QByteArray("late-player"));
        QCOMPARE(t.read(t.dest + "/config/options"), QByteArray("updated"));
        // No approval on the next update, even for a previously approved world.
        QVERIFY(t.put(t.stage + '/' + changed + "/level.dat", "later"));
        QVERIFY(InstanceOverlay::apply(t.dest, t.stage, { old }));
        QCOMPARE(t.read(t.dest + '/' + changed + "/level.dat"), QByteArray("pack"));
        QCOMPARE(t.read(old), QByteArray("keep-old"));
        QVERIFY(t.clean());
    }
}

static void checkSaveInteraction()
{
    Tree t;
    QVERIFY(t.init());
    const auto root = t.dest + "/Managed";
    QVERIFY(t.put(root + "/instance.cfg", "[General]\nInstanceType=OneSix\nname=Managed\n"));
    QVERIFY(t.put(root + "/minecraft/saves/A/level.dat", "A-original"));
    QVERIFY(t.put(root + "/minecraft/saves/B/level.dat", "B-original"));
    QVERIFY(t.put(root + "/minecraft/saves/C/level.dat", "C-original"));
    InstanceList model(APPLICATION->settings(), t.dest);
    model.loadList();
    auto* target = model.getInstanceById("Managed");
    QVERIFY(target);
    struct Pending final : InstanceTask {
        explicit Pending(BaseInstance* target, UserInteraction* nested = nullptr) : other(nested) { bindUpdate(target); }
        UserInteraction* other;
        void executeTask() override
        {
            m_filesToRemove.append(m_update->root + "/minecraft/saves/A/level.dat");
            if (!Tree::put(m_stagingPath + "/minecraft/saves/A/level.dat", "A-pack") ||
                !Tree::put(m_stagingPath + "/minecraft/saves/B/level.dat", "B-pack") ||
                !Tree::put(m_stagingPath + "/minecraft/saves/C/level.dat", "C-pack") ||
                !Tree::put(m_stagingPath + "/minecraft/saves/New/level.dat", "new")) {
                emitFailed("fixture");
                return;
            }
            if (other) {
                ScopedUserInteraction nested(*other);
                emitSucceeded();
            } else {
                emitSucceeded();
            }
        }
    };
    struct Interaction final : UserInteraction {
        QStringList prompts;
        void status(const QString&) override {}
        void deviceCode(const QString&, const QString&, int) override {}
        std::optional<QString> input(const QString&, bool) override { return std::nullopt; }
        std::optional<int> select(const QString& prompt, const QJsonArray& choices) override
        {
            prompts << prompt;
            if (choices.size() != 2 || prompt.contains("saves/C"))
                return std::nullopt;
            return prompt.contains("saves/B") ? 1 : 0;
        }
    } interaction;
    ScopedUserInteraction scope(interaction);
    std::unique_ptr<Task> task(model.wrapInstanceTask(new Pending(target)));
    task->start();
    QVERIFY(task->wasSuccessful());
    QCOMPARE(interaction.prompts.size(), 3);
    QCOMPARE(t.read(root + "/minecraft/saves/A/level.dat"), QByteArray("A-original"));
    QCOMPARE(t.read(root + "/minecraft/saves/B/level.dat"), QByteArray("B-pack"));
    QCOMPARE(t.read(root + "/minecraft/saves/C/level.dat"), QByteArray("C-original"));
    QCOMPARE(t.read(root + "/minecraft/saves/New/level.dat"), QByteArray("new"));

    // No consent carries over. A nested dispatcher must not answer for us.
    QVERIFY(t.put(root + "/minecraft/saves/B/level.dat", "player-edit"));
    Interaction other;
    std::unique_ptr<Task> nested(model.wrapInstanceTask(new Pending(model.getInstanceById("Managed"), &other)));
    nested->start();
    QVERIFY(nested->wasSuccessful());
    QVERIFY(other.prompts.isEmpty());
    QCOMPARE(interaction.prompts.size(), 3);
    QCOMPARE(t.read(root + "/minecraft/saves/B/level.dat"), QByteArray("player-edit"));

    // Cancelling the whole API operation is different from keeping one save.
    interaction.prompts.clear();
    ScopedUserInteraction cancelScope(interaction, [&] { return interaction.prompts.size() >= 2; });
    std::unique_ptr<Task> cancelled(model.wrapInstanceTask(new Pending(model.getInstanceById("Managed"))));
    QSignalSpy aborted(cancelled.get(), &Task::aborted);
    cancelled->start();
    QCOMPARE(aborted.count(), 1);
    QCOMPARE(t.read(root + "/minecraft/saves/B/level.dat"), QByteArray("player-edit"));
}

// Exercise the actual commit + publish path, not just the live settings cache.
static void checkUpdateConfig(bool deferSave)
{
    Tree t;
    QVERIFY(t.init());
    const QString id = "CustomPack";
    const auto root = t.dest + "/" + id;
    const auto cfg = root + "/instance.cfg";
    const auto stagedCfg = t.stage + "/instance.cfg";
    QVERIFY(t.put(cfg, "[General]\nConfigVersion=1.3\nInstanceType=OneSix\nname=My pack\niconKey=custom-icon\n"
                       "notes=keep my notes\ntotalTimePlayed=12345\nOverrideMemory=true\nMaxMemAlloc=6144\n"
                       "OverrideJavaArgs=true\nJvmArgs=-XX:+UseG1GC\nManagedPack=true\nManagedPackType=modrinth\n"
                       "ManagedPackID=project\nManagedPackVersionID=v1\n[Extension]\nCustomKey=local-only\n"));
    QVERIFY(t.put(stagedCfg, "[General]\nConfigVersion=1.3\nInstanceType=OneSix\nname=Pack v2\niconKey=modrinth\n"
                             "OverrideMemory=false\nMaxMemAlloc=1024\nManagedPack=true\nManagedPackType=modrinth\n"
                             "ManagedPackID=project\nManagedPackName=Pack\nManagedPackVersionID=v2\nManagedPackVersionName=2.0\n"));
    QVERIFY(t.put(t.stage + "/.minecraft/mods/new.jar", "updated"));
    InstanceList model(APPLICATION->settings(), t.dest);
    model.loadList();
    auto* target = model.getInstanceById(id);
    QVERIFY(target);
    QCOMPARE(target->getManagedPackVersionID(), QStringLiteral("v1"));
    struct Pending final : InstanceTask {
        void executeTask() override {}
        void prepare(BaseInstance* target, const QString& stage)
        {
            bindUpdate(target);
            setStagingPath(stage);
            m_createdInstance = std::make_unique<MinecraftInstance>(
                APPLICATION->settings(), std::make_unique<INISettingsObject>(stage + "/instance.cfg"), stage);
        }
    } update;
    update.prepare(target, t.stage);
    {
        // A later settings flush must not mask the overlay publishing the pack's
        // default config. Read bytes under a fresh INI path to bypass QSettings caching.
        std::unique_ptr<SettingsObject::Lock> lock;
        if (deferSave)
            lock = std::make_unique<SettingsObject::Lock>(target->settings());
        QVERIFY(model.commitStagedInstance(t.stage, update, {}, update, t.dest));
        QCOMPARE(t.read(root + "/.minecraft/mods/new.jar"), QByteArray("updated"));
        INIFile committed;
        QVERIFY(committed.loadFile(t.read(cfg)));
        QCOMPARE(committed.value("name").toString(), QStringLiteral("My pack"));
        QCOMPARE(committed.value("Extension/CustomKey").toString(), QStringLiteral("local-only"));
    }
    INIFile saved;
    QVERIFY(saved.loadFile(t.read(cfg)));
    QCOMPARE(saved.value("name").toString(), QStringLiteral("My pack"));
    QCOMPARE(saved.value("iconKey").toString(), QStringLiteral("custom-icon"));
    QCOMPARE(saved.value("notes").toString(), QStringLiteral("keep my notes"));
    QCOMPARE(saved.value("totalTimePlayed").toLongLong(), 12345LL);
    QVERIFY(saved.value("OverrideMemory").toBool());
    QCOMPARE(saved.value("MaxMemAlloc").toInt(), 6144);
    QVERIFY(saved.value("OverrideJavaArgs").toBool());
    QCOMPARE(saved.value("JvmArgs").toString(), QStringLiteral("-XX:+UseG1GC"));
    QCOMPARE(saved.value("Extension/CustomKey").toString(), QStringLiteral("local-only"));
    QCOMPARE(saved.value("ManagedPackVersionID").toString(), QStringLiteral("v2"));
    QCOMPARE(saved.value("ManagedPackVersionName").toString(), QStringLiteral("2.0"));
    QCOMPARE(target->name(), QStringLiteral("My pack"));
    QCOMPARE(target->getManagedPackVersionID(), QStringLiteral("v2"));
}
} // namespace OverlayFixture

void ClassicWorkflowTest::overlayReplacesOnlyFilesAndKeepsStaging()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    const auto old = t.dest + "/mods/old.jar.disabled";
    const auto both = t.dest + "/mods/same.jar";
    QVERIFY(t.put(old, "obsolete"));
    QVERIFY(t.put(both, "old"));
    QVERIFY(t.put(t.dest + "/.keep", "keep"));
    QVERIFY(t.put(t.dest + "/saves/world/level.dat", "world"));
    QVERIFY(t.put(t.stage + "/mods/same.jar", "new"));
    QVERIFY(t.put(t.stage + "/.config/配置.txt", "added"));
    QVERIFY(QDir().mkpath(t.stage + "/empty"));
    QVERIFY(InstanceOverlay::apply(t.dest, t.stage, { old, old, both, t.dest + "/absent/legacy.jar" }));
    QCOMPARE(t.read(both), QByteArray("new"));
    QCOMPARE(t.read(t.stage + "/mods/same.jar"), QByteArray("new"));
    QCOMPARE(t.read(t.dest + "/.config/配置.txt"), QByteArray("added"));
    QCOMPARE(t.read(t.dest + "/.keep"), QByteArray("keep"));
    QCOMPARE(t.read(t.dest + "/saves/world/level.dat"), QByteArray("world"));
    QVERIFY(!QFileInfo::exists(old));
    QVERIFY(!QFileInfo::exists(t.dest + "/empty"));
    QVERIFY(!QFileInfo::exists(t.dest + "/absent"));
    QVERIFY(t.clean());

    OverlayFixture::checkSaveProtection();
    OverlayFixture::checkSaveInteraction();
    OverlayFixture::checkUpdateConfig(false);
    OverlayFixture::checkUpdateConfig(true);
}

void ClassicWorkflowTest::overlayRejectsUnsafeRemovalsAndConflicts()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    const auto old = t.dest + "/a";
    QVERIFY(t.put(old, "original"));
    QVERIFY(t.put(t.stage + "/a", "replacement"));
    QVERIFY(t.put(t.outside + "/file", "external"));
    QVERIFY(QDir().mkdir(t.dest + "/empty"));
    QStringList invalid{ "", "relative", t.dest, t.dest + "/empty", t.outside + "/file", t.dest + "/../instance-other/file",
                         t.dest + "/empty/../a", t.dest + "/a/child", t.stage + "/a" };
#ifdef Q_OS_WIN
    invalid << old + ":stream" << old + "." << t.dest + "/NUL.txt";
#endif
    for (const auto& path : invalid) {
        QVERIFY2(!InstanceOverlay::apply(t.dest, t.stage, { old, path }), qPrintable(path));
        QCOMPARE(t.read(old), QByteArray("original"));
        QCOMPARE(t.read(t.outside + "/file"), QByteArray("external"));
        QVERIFY(QFileInfo(t.dest + "/empty").isDir());
    }
    QVERIFY(!InstanceOverlay::apply(t.dest, t.dest, {}));
    QVERIFY(!InstanceOverlay::apply(t.dest, t.dest + "/empty", {}));
    QVERIFY(!InstanceOverlay::apply(t.dest, t.base, {}));
    QVERIFY(t.put(t.stage + "/empty", "not a directory"));
    QVERIFY(!InstanceOverlay::apply(t.dest, t.stage, { old }));
    QCOMPARE(t.read(old), QByteArray("original"));
    QVERIFY(QFileInfo(t.dest + "/empty").isDir());
    QVERIFY(t.clean());
}

void ClassicWorkflowTest::overlayRejectsDirectoryLinks()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    QVERIFY(t.put(t.outside + "/file", "external"));
    QVERIFY(t.put(t.stage + "/link/file", "replacement"));
    std::error_code ec;
    std::filesystem::create_directory_symlink(InstanceOverlay::detail::native(t.outside), InstanceOverlay::detail::native(t.dest + "/link"), ec);
    if (ec)
        QSKIP("Directory symlinks unavailable on this volume or account");
    QVERIFY(!InstanceOverlay::apply(t.dest, t.stage, {}));
    QVERIFY(!InstanceOverlay::apply(t.dest, t.stage, { t.dest + "/link/file" }));
    QVERIFY(!InstanceOverlay::apply(t.dest + "/link", t.stage, {}));
    QVERIFY(!InstanceOverlay::apply(t.stage, t.dest, {}));
    QCOMPARE(t.read(t.outside + "/file"), QByteArray("external"));
}

void ClassicWorkflowTest::overlayRejectsHardLinks()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    QVERIFY(t.put(t.outside + "/file", "external"));
    std::error_code ec;
    std::filesystem::create_hard_link(InstanceOverlay::detail::native(t.outside + "/file"), InstanceOverlay::detail::native(t.stage + "/file"), ec);
    if (ec)
        QSKIP("Hard links unavailable on this volume");
    QVERIFY(!InstanceOverlay::apply(t.dest, t.stage, {}));
    QVERIFY(!InstanceOverlay::apply(t.stage, t.dest, { t.stage + "/file" }));
    QCOMPARE(t.read(t.outside + "/file"), QByteArray("external"));
}

void ClassicWorkflowTest::overlayRollbackPreservesBlockedBackup()
{
    // Exercise the same undo journal as apply(), including an occupied restore target.
    using namespace InstanceOverlay::detail;
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    const auto root = native(t.dest);
    Plan plan;
    QVERIFY(t.put(t.dest + "/saved-a", "original"));
    QVERIFY(t.put(t.dest + "/a", "published"));
    QVERIFY(t.put(t.dest + "/new", "published"));
    QVERIFY(t.put(t.dest + "/saved-b", "removed"));
    QVERIFY(t.put(t.dest + "/saved-c", "recoverable"));
    QVERIFY(QDir().mkdir(t.dest + "/c"));
    plan["a"] = { true, root / "saved-a", true };
    plan["new"] = { true, {}, true };
    plan["b"] = { false, root / "saved-b", false };
    plan["c"] = { false, root / "saved-c", false };
    rollback(root, plan);
    QCOMPARE(t.read(t.dest + "/a"), QByteArray("original"));
    QCOMPARE(t.read(t.dest + "/b"), QByteArray("removed"));
    QVERIFY(!QFileInfo::exists(t.dest + "/new"));
    QVERIFY(QFileInfo(t.dest + "/c").isDir());
    QCOMPARE(t.read(t.dest + "/saved-c"), QByteArray("recoverable"));
}

#ifdef Q_OS_WIN
void ClassicWorkflowTest::overlayWindowsJunction()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    QVERIFY(t.put(t.outside + "/file", "external"));
    QVERIFY(t.put(t.stage + "/junction/file", "replacement"));
    QProcess junction;
    junction.setWorkingDirectory(t.base);
    junction.start("cmd.exe", { "/d", "/c", "mklink", "/J", "instance\\junction", "instance-other" });
    if (!junction.waitForFinished() || junction.exitCode() != 0)
        QSKIP("Cannot create a junction on this volume");
    QVERIFY(QFileInfo(t.dest + "/junction").isJunction());
    QVERIFY(!InstanceOverlay::apply(t.dest, t.stage, {}));
    QVERIFY(!InstanceOverlay::apply(t.stage, t.dest, {}));
    QVERIFY(!InstanceOverlay::apply(t.dest + "/junction", t.stage, {}));
    QCOMPARE(t.read(t.outside + "/file"), QByteArray("external"));
}

void ClassicWorkflowTest::overlayWindowsLockedRemovalRollsBack()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    QVERIFY(t.put(t.dest + "/a", "original"));
    QVERIFY(t.put(t.stage + "/a", "replacement"));
    QVERIFY(t.put(t.dest + "/b", "obsolete"));
    const auto locked = t.dest + "/z";
    QVERIFY(t.put(locked, "locked"));
    HANDLE handle = CreateFileW(locked.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(handle != INVALID_HANDLE_VALUE);
    const auto closeHandle = qScopeGuard([&] { CloseHandle(handle); });
    QVERIFY(!InstanceOverlay::apply(t.dest, t.stage, { t.dest + "/b", locked }));
    QCOMPARE(t.read(t.dest + "/a"), QByteArray("original"));
    QCOMPARE(t.read(t.dest + "/b"), QByteArray("obsolete"));
    QCOMPARE(t.read(t.stage + "/a"), QByteArray("replacement"));
    QVERIFY(t.clean());
}
#endif

void ClassicWorkflowTest::staleUpdateCannotRebind()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    const QString id = "Shared";
    const auto oldPath = t.dest + "/" + id;
    const auto newPath = t.outside + "/" + id;
    for (const auto& path : { oldPath, newPath }) {
        QVERIFY(t.put(path + "/instance.cfg", "[General]\nInstanceType=OneSix\nname=Shared\n"));
        QVERIFY(t.put(path + "/keep", "original"));
    }
    InstanceList model(APPLICATION->settings(), t.dest);
    model.loadList();
    QPointer<BaseInstance> old = model.getInstanceById(id);
    QVERIFY(old);
    struct Pending final : InstanceTask {
        using InstanceTask::bindUpdate;
        void executeTask() override {}
    } update;
    update.bindUpdate(old);
    QVERIFY(t.put(t.stage + "/keep", "replacement"));
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    for (int i = 0; i < 4; ++i)
        model.loadList();
    QCOMPARE(model.getInstanceById(id), old.data());
    changed.clear();
    old->propertiesChanged(old);
    QCOMPARE(changed.count(), 1);
    model.setPrismStores({ t.outside });
    QVERIFY(!old && !update.updateTarget());
    auto* replacement = model.getInstanceById(id);
    QVERIFY(replacement);
    QCOMPARE(QFileInfo(replacement->instanceRoot()).canonicalFilePath(), QFileInfo(newPath).canonicalFilePath());
    QVERIFY(!model.commitStagedInstance(t.stage, update, {}, update, t.dest));
    QCOMPARE(t.read(newPath + "/keep"), QByteArray("original"));
    QCOMPARE(t.read(oldPath + "/keep"), QByteArray("original"));
    QCOMPARE(t.read(t.stage + "/keep"), QByteArray("replacement"));
}
