// SPDX-License-Identifier: GPL-3.0-only
// Local Linux installation only. The parent owns release discovery, download and UI.
#include <QCoreApplication>
#include <QProcess>
#include <QTextStream>
#include "PortableUpdate.h"

static int fail(const QString& message)
{
    QTextStream(stdout) << message << Qt::endl;
    return 1;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments().mid(1);
    if (args.size() != 4 && args.size() != 5) return fail("Invalid installer arguments");
    const auto bin = app.applicationDirPath();
    const auto image = AppImageUpdate::runningImage(bin);
    const auto portable = LinuxPortable::runningRoot(bin);
    if (image.isEmpty() && portable.isEmpty()) return fail("Unsupported package layout");
    const auto data = args[2], entry = args[3];
    if (!QStringList{"classic", "neo", "none"}.contains(entry)) return fail("Unknown entry");
    auto env = AppImageUpdate::cleanEnvironment();
    env.insert("LUNA_LAUNCHER_DATA", data);
    if (!portable.isEmpty() && args.size() == 4) {
        QTemporaryDir runtime(QDir::tempPath() + "/luna-worker-XXXXXX");
        QString error;
        if (!runtime.isValid() || !PortableUpdate::copyProgram(portable, runtime.path(), error)) return fail(error);
        QProcess worker;
        worker.setProcessEnvironment(env);
        worker.setWorkingDirectory(runtime.path());
        worker.setProcessChannelMode(QProcess::ForwardedChannels);
        worker.start(runtime.filePath("AppRun"), QStringList{"--luna-entry", "install-worker"} + args + QStringList{portable});
        if (!worker.waitForFinished(-1) || worker.exitStatus() != QProcess::NormalExit) return fail(worker.errorString());
        return worker.exitCode();
    }
    QFile manifestFile(args[0]);
    if (!manifestFile.open(QIODevice::ReadOnly) || manifestFile.size() > 65536) return fail("Invalid manifest");
    const auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    const auto version = manifest.value("version").toString();
    const auto arch = LinuxPortable::architecture();
    const bool neo = QFileInfo::exists(bin + "/luna-neo-ui");
    const auto item = image.isEmpty() ? LinuxPortable::artifact(manifest, arch, neo) : AppImageUpdate::artifact(manifest, arch, neo);
    if (item.isEmpty() || item.value("asset").toString() != QFileInfo(args[1]).fileName() || !ReleaseUpdate::verifyPackage(args[1], item))
        return fail("Package verification failed");
    const auto health = [&](const QString& path) {
        QProcess probe;
        auto offscreen = env;
        offscreen.insert("QT_QPA_PLATFORM", "offscreen");
        probe.setProcessEnvironment(offscreen);
        QStringList flags{"--luna-entry", "classic", "--version"};
        if (!image.isEmpty()) flags.prepend("--appimage-extract-and-run");
        probe.start(image.isEmpty() ? path + "/AppRun" : path, flags);
        if (!probe.waitForFinished(30000) || probe.exitStatus() != QProcess::NormalExit || probe.exitCode()) return false;
        const auto match = QRegularExpression("(?:^|\\n)LunaLauncher ([^\\s]+)").match(QString::fromUtf8(probe.readAllStandardOutput()));
        return match.hasMatch() && ReleaseUpdate::normalizedVersion(match.captured(1)) == ReleaseUpdate::normalizedVersion(version);
    };
    QString backup, program;
    if (image.isEmpty()) {
        if (args[4] == portable || LinuxPortable::runningRoot(args[4] + "/usr/bin") != args[4]) return fail("Invalid portable target");
        const auto result = PortableUpdate::replace(args[4], args[1], item, version, data, health);
        if (!result.success) return fail(result.error);
        backup = result.backup;
        program = args[4] + "/AppRun";
    } else {
        if (!AppImageUpdate::validImage(args[1], arch)) return fail("Invalid AppImage");
        const auto result = AppImageUpdate::replace(image, args[1], item, health);
        if (!result.success) return fail(result.error);
        backup = result.backup;
        program = image;
    }
    QFile marker(QDir(data).filePath(".lunalauncher_update.success"));
    if (marker.open(QIODevice::WriteOnly)) marker.write(backup.toUtf8());
    marker.close();
    QTextStream(stdout) << "Backup: " << backup << Qt::endl;
    if (entry != "none") {
        QProcess restart;
        restart.setProgram(program);
        restart.setWorkingDirectory(QFileInfo(program).absolutePath());
        restart.setProcessEnvironment(env);
        restart.setArguments({"--luna-entry", entry});
        restart.setStandardOutputFile(QProcess::nullDevice());
        if (!restart.startDetached()) return fail("Update complete. Restart manually.");
    }
    return 0;
}
