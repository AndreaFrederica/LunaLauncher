// SPDX-License-Identifier: GPL-3.0-only
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <filesystem>
#include <memory>
#include "Application.h"
#include "minecraft/MinecraftInstance.h"
#include "modplatform/ftb/FTBPackInstallTask.h"
#include "settings/INISettingsObject.h"

#ifndef Q_MOC_RUN
namespace FtbFixture {
// Inject the two resolver outputs without starting the live manifest fetch.
// Explicit instantiation keeps access local to the test translation unit.
template <class Tag, typename Tag::Type Member>
struct Access {
    friend typename Tag::Type get(Tag) { return Member; }
};
struct Version {
    using Type = FTB::Version FTB::PackInstallTask::*;
    friend Type get(Version);
};
struct Blocked {
    using Type = QList<BlockedMod> FTB::PackInstallTask::*;
    friend Type get(Blocked);
};
template struct Access<Version, &FTB::PackInstallTask::m_version>;
template struct Access<Blocked, &FTB::PackInstallTask::m_blockedMods>;

// An erroneous downloadFiles() after emitFailed() won't emit succeeded()
// (Task suppresses it), but it WILL call saveNow() before checking the flag.
struct SaveProbe : MinecraftInstance {
    using MinecraftInstance::MinecraftInstance;
    int saves = 0;
    void saveNow() override { ++saves; }
};
struct Setup : InstanceTask {
    static SaveProbe* prepare(FTB::PackInstallTask& task, const QString& stage)
    {
        task.setParentSettings(APPLICATION->settings());
        task.setStagingPath(stage);
        task.setDownloadGameFiles(false);
        auto instance = std::make_unique<SaveProbe>(APPLICATION->settings(),
                                                    std::make_unique<INISettingsObject>(QDir(stage).filePath("instance.cfg")), stage);
        auto* probe = instance.get();
        task.*(&Setup::m_createdInstance) = std::move(instance);
        task.*(&Setup::m_state) = Task::State::Running;
        return probe;
    }
};
}  // namespace FtbFixture
#endif

void ClassicWorkflowTest::ftbInstallDestinations_data()
{
    QTest::addColumn<bool>("blocked");
    QTest::addColumn<QString>("folder");
    QTest::addColumn<QString>("leaf");
    QTest::addColumn<QString>("expected");  // empty means rejection
    QTest::addColumn<QString>("fixture");
    for (bool copy : { false, true }) {
        auto row = [copy](const char* label, QString dir, QString name, QString output = {}, QString setup = {}) {
            QTest::addRow("%s-%s", copy ? "copy" : "download", label) << copy << dir << name << output << setup;
        };
        row("root", "", "ok.jar", "ok.jar");
        row("nested", "./mods\\sub//", "ok.jar", "mods/sub/ok.jar");
        row("parent", "../../outside", "new.jar");
        row("backslash", "..\\..\\outside", "new.jar");
        row("embedded-parent", "mods/../other", "new.jar");
        row("absolute", "", "new.jar", {}, "absolute");
        row("drive", "C:mods", "new.jar");
        row("stream", "mods", "new.jar:stream");
        row("empty", "mods", "");
        row("dot", "mods", ".");
        row("leaf-parent", "", "../../outside/new.jar");
        row("leaf-subdir", "mods", "a\\new.jar");
        row("trailing-space", ".. ", "new.jar");
        row("nul", "mods", QStringLiteral("new\0.jar"));
        row("link", "linked", "new.jar", {}, "link");
        row("leaf-link", "mods", "new.jar", {}, "leaf-link");
        row("collision", "file", "new.jar", {}, "collision");
#ifdef Q_OS_WIN
        row("device", "mods", "NUL.jar");
#endif
        if (copy) {
            row("missing-source", "mods", "new.jar", {}, "missing");
            row("no-overwrite", "mods", "new.jar", {}, "existing");
        }
    }
}

void ClassicWorkflowTest::ftbInstallDestinations()
{
    QFETCH(bool, blocked);
    QFETCH(QString, folder);
    QFETCH(QString, leaf);
    QFETCH(QString, expected);
    QFETCH(QString, fixture);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto stage = temp.filePath("stage");
    const QDir mc(temp.filePath("stage/.minecraft"));
    const auto outside = temp.filePath("outside");
    QVERIFY(QDir().mkpath(outside));
    QVERIFY(QDir().mkpath(mc.filePath("mods")));
    auto put = [](const QString& path, const QByteArray& data) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    const auto source = temp.filePath("source.jar");
    QVERIFY(put(source, "payload"));
    QVERIFY(put(temp.filePath("outside/guard"), "untouched"));
    if (fixture == "absolute")
        folder = outside;
    if (fixture == "collision")
        QVERIFY(put(mc.filePath("file"), "file"));
    if (fixture == "existing")
        QVERIFY(put(mc.filePath("mods/new.jar"), "original"));
    if (fixture == "link" || fixture == "leaf-link") {
        std::error_code error;
        if (fixture == "link")
            std::filesystem::create_directory_symlink(QFileInfo(outside).filesystemFilePath(),
                                                      QFileInfo(mc.filePath("linked")).filesystemFilePath(), error);
        else
            std::filesystem::create_symlink(QFileInfo(temp.filePath("outside/guard")).filesystemFilePath(),
                                            QFileInfo(mc.filePath("mods/new.jar")).filesystemFilePath(), error);
        if (error)
            QSKIP("Cannot create a symlink in this environment");
    }

    FTB::PackInstallTask task(FTB::Modpack{}, QStringLiteral("fixture"));
    auto* probe = FtbFixture::Setup::prepare(task, stage);
    QSignalSpy failed(&task, &Task::failed), finished(&task, &Task::finished);
    QSignalSpy succeeded(&task, &Task::succeeded), aborted(&task, &Task::aborted);
    if (blocked) {
        BlockedMod mod;
        mod.localPath = fixture == "missing" ? temp.filePath("missing.jar") : source;
        mod.name = leaf;
        mod.targetFolder = folder;
        BlockedMod ignored = mod;
        ignored.targetFolder = "../../outside";
        ignored.name = "ignored.jar";
        mod.matched = true;
        task.*get(FtbFixture::Blocked{}) = { ignored, mod };
        QVERIFY(QMetaObject::invokeMethod(&task, "onModDownloadSucceeded", Qt::DirectConnection));
    } else {
        auto& files = (task.*get(FtbFixture::Version{})).files;
        FTB::VersionFile file{};
        file.url = QUrl::fromLocalFile(source).toString();
        file.path = "../../outside";
        file.name = "ignored.jar";
        file.serverOnly = true;
        files.append(file);
        file.serverOnly = false;
        if (expected.isEmpty()) {
            file.path = "mods";
            file.name = "first.jar";
            files.append(file);
        }
        file.path = folder;
        file.name = leaf;
        files.append(file);
        QVERIFY(QMetaObject::invokeMethod(&task, "onCreateInstanceSucceeded", Qt::DirectConnection));
        if (!expected.isEmpty())
            QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    }
    const bool ok = !expected.isEmpty();
    QCOMPARE(task.getState(), ok ? Task::State::Succeeded : Task::State::Failed);
    QCOMPARE(task.failReason().isEmpty(), ok);
    QVERIFY(!task.canAbort());
    QVERIFY(!task.abort());
    if (!ok) {
        const auto reason = fixture == "missing" || fixture == "existing"
                                ? FTB::PackInstallTask::tr("Failed to copy blocked mod %1.").arg(leaf)
                                : (blocked ? FTB::PackInstallTask::tr("Invalid FTB blocked mod destination: %1/%2")
                                           : FTB::PackInstallTask::tr("Invalid FTB download destination: %1/%2"))
                                      .arg(folder, leaf);
        QCOMPARE(task.failReason(), reason);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.first().first().toString(), task.failReason());
    }
    // Replay late callbacks; neither may start another stage after completion.
    QVERIFY(QMetaObject::invokeMethod(&task, "onCreateInstanceSucceeded", Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(&task, "onModDownloadSucceeded", Qt::DirectConnection));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(failed.count(), ok ? 0 : 1);
    QCOMPARE(succeeded.count(), ok ? 1 : 0);
    QCOMPARE(aborted.count(), 0);
    QCOMPARE(probe->saves, ok ? 1 : 0);
    QVERIFY(task.getSubTasks().isEmpty());
    QVERIFY(!QFileInfo::exists(mc.filePath("mods/first.jar")));
    QCOMPARE(QDir(outside).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{ "guard" });
    QFile guard(temp.filePath("outside/guard"));
    QVERIFY(guard.open(QIODevice::ReadOnly));
    QCOMPARE(guard.readAll(), QByteArray("untouched"));
    if (ok || fixture == "existing") {
        QFile result(mc.filePath(ok ? expected : QStringLiteral("mods/new.jar")));
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), ok ? QByteArray("payload") : QByteArray("original"));
    }
}
