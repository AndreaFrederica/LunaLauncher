// SPDX-License-Identifier: GPL-3.0-only
#include "Application.h"
#include "InstanceList.h"
#include "InstanceTask.h"
#include "settings/INISettingsObject.h"
#include "ui/dialogs/NewInstanceDialog.h"
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QProcess>
#include <QScopeGuard>
#include <QStyle>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <filesystem>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace TemplateSafetyFixture {
enum Scenario { SourceFile, SourceDirectory, OutputFile, DanglingOutput, OutputDirectory, GameRoot, OutputHardLink,
                DeniedRead, DeniedWrite, SourceJunction, OutputJunction, GameJunction, PermissionHint };

static bool put(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

static QByteArray contents(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

static bool linkTo(const QString& target, const QString& path, bool directory)
{
    // QFile::link creates a shortcut on Windows, not a symbolic link.
#ifdef Q_OS_WIN
    const auto link = QDir::toNativeSeparators(path).toStdWString();
    const auto value = QDir::toNativeSeparators(target).toStdWString();
    const DWORD flags = directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    return CreateSymbolicLinkW(link.c_str(), value.c_str(), flags | 0x2 /* allow unprivileged creation */) ||
           CreateSymbolicLinkW(link.c_str(), value.c_str(), flags);
#else
    std::error_code ec;
    if (directory)
        std::filesystem::create_directory_symlink(QFileInfo(target).filesystemFilePath(), QFileInfo(path).filesystemFilePath(), ec);
    else
        std::filesystem::create_symlink(QFileInfo(target).filesystemFilePath(), QFileInfo(path).filesystemFilePath(), ec);
    return !ec;
#endif
}

#ifdef Q_OS_WIN
static void checkHint(const QString& source)
{
    // NewInstanceDialog also constructs catalog pages. Keep their requests on loopback.
    QTcpServer sink;
    QVERIFY(sink.listen(QHostAddress::LocalHost));
    QObject::connect(&sink, &QTcpServer::newConnection, &sink, [&] {
        while (auto* socket = sink.nextPendingConnection())
            socket->abort();
    });
    auto network = APPLICATION->network();
    const auto proxy = network->proxy();
    auto* settings = APPLICATION->settings();
    const auto previous = settings->get("TemplateDir");
    const auto restore = qScopeGuard([&] {
        settings->set("TemplateDir", previous);
        network->setProxy(proxy);
    });
    network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", sink.serverPort()));
    settings->set("TemplateDir", source);
    NewInstanceDialog dialog(QStringLiteral(""));
    auto* option = dialog.findChild<QCheckBox*>("copyTemplateDir");
    QVERIFY(option && option->isEnabled() && option->isChecked());
    QCOMPARE(option->toolTip(), NewInstanceDialog::tr("On Windows, symbolic links may require admin permission to create."));
    if (!dialog.style()->standardIcon(QStyle::SP_VistaShield).isNull())
        QVERIFY(!option->icon().isNull());
    option->setChecked(false);
    QVERIFY(!dialog.copyTemplateDir());
}
#endif
} // namespace TemplateSafetyFixture

void ClassicWorkflowTest::templateSafety_data()
{
    using namespace TemplateSafetyFixture;
    QTest::addColumn<int>("scenario");
    QTest::newRow("preserve-relative-file-link") << int(SourceFile);
    QTest::newRow("preserve-relative-directory-link") << int(SourceDirectory);
    QTest::newRow("reject-output-file-link") << int(OutputFile);
    QTest::newRow("reject-dangling-output-link") << int(DanglingOutput);
    QTest::newRow("reject-output-directory-link") << int(OutputDirectory);
    QTest::newRow("reject-game-root-link") << int(GameRoot);
    QTest::newRow("isolate-output-hard-link") << int(OutputHardLink);
    QTest::newRow("unreadable-template-file") << int(DeniedRead);
    QTest::newRow("read-only-pack-file") << int(DeniedWrite);
#ifdef Q_OS_WIN
    QTest::newRow("reject-template-junction") << int(SourceJunction);
    QTest::newRow("reject-output-junction") << int(OutputJunction);
    QTest::newRow("reject-game-root-junction") << int(GameJunction);
    QTest::newRow("windows-link-permission-hint") << int(PermissionHint);
#endif
}

void ClassicWorkflowTest::templateSafety()
{
    using namespace TemplateSafetyFixture;
    QFETCH(int, scenario);
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto source = temp.filePath("template");
    const auto stage = temp.filePath("stage");
    const auto outside = temp.filePath("outside");
    const bool rootLink = scenario == GameRoot || scenario == GameJunction;
    const auto game = stage + (rootLink ? "/minecraft" : "/.minecraft");
    const auto input = source + "/blocked";
    const auto output = game + "/blocked";
    const auto sentinel = outside + "/sentinel";
    QVERIFY(put(sentinel, "outside-original"));
    QVERIFY(put(source + "/zz-safe", "safe-sibling"));
    QVERIFY(QDir().mkpath(rootLink ? stage : game));

    INISettingsObject settings(temp.filePath("test.cfg"));
    settings.registerSetting("TemplateDir", source);
    struct Probe final : InstanceTask {
        void executeTask() override {}
    } task;
    task.setParentSettings(&settings);
    task.setStagingPath(stage);
    task.setCopyTemplateDir(true);

    if (scenario == SourceFile || scenario == SourceDirectory || scenario == PermissionHint) {
        const bool directory = scenario == SourceDirectory;
        const auto parent = source + "/nested";
        const auto link = parent + "/alias";
        const auto copied = game + "/nested/alias";
        QVERIFY(put(parent + (directory ? "/real/data" : "/real"), "payload"));
        if (!linkTo("real", link, directory))
            QSKIP("Cannot create the source symbolic link on this volume/account");
        QVERIFY(QFileInfo(link).isSymbolicLink());
#ifdef Q_OS_WIN
        if (scenario == PermissionHint) {
            checkHint(source);
            return;
        }
#endif
        // Developer-mode creation can work even when the STL copy API lacks privilege.
        std::error_code ec;
        const auto probe = QFileInfo(temp.filePath("link-probe")).filesystemFilePath();
        std::filesystem::copy_symlink(QFileInfo(link).filesystemFilePath(), probe, ec);
        const bool canCopy = !ec;
        task.applyTemplate();
        QCOMPARE(contents(game + "/zz-safe"), QByteArray("safe-sibling"));
        QVERIFY(QFileInfo(link).isSymbolicLink());
        if (!canCopy) {
            QCOMPARE(task.warnings().size(), 1);
            QVERIFY(!QFileInfo::exists(copied) && !QFileInfo(copied).isSymbolicLink());
            return;
        }
        QVERIFY(task.warnings().isEmpty());
        QVERIFY(QFileInfo(copied).isSymbolicLink());
        const auto target = std::filesystem::read_symlink(QFileInfo(copied).filesystemFilePath(), ec);
        QVERIFY(!ec && target == std::filesystem::path("real"));
        QCOMPARE(contents(copied + (directory ? "/data" : "")), QByteArray("payload"));
        return;
    }

    if (scenario == OutputHardLink) {
        QVERIFY(put(input, "template-value"));
        std::error_code ec;
        const auto original = QFileInfo(sentinel).filesystemFilePath();
        const auto alias = QFileInfo(output).filesystemFilePath();
        std::filesystem::create_hard_link(original, alias, ec);
        if (ec)
            QSKIP("Cannot create a hard link on this temporary volume");
        QVERIFY(std::filesystem::equivalent(original, alias, ec) && !ec);
        task.applyTemplate();
        // Either refuse the alias with a warning or replace it with an independent file.
        // Writing through the alias must never modify data outside the game tree.
        QCOMPARE(contents(sentinel), QByteArray("outside-original"));
        QCOMPARE(contents(game + "/zz-safe"), QByteArray("safe-sibling"));
        if (task.warnings().isEmpty()) {
            QCOMPARE(contents(output), QByteArray("template-value"));
            QVERIFY(!std::filesystem::equivalent(original, alias, ec) && !ec);
        } else {
            QCOMPARE(task.warnings().size(), 1);
            QCOMPARE(contents(output), QByteArray("outside-original"));
        }
        return;
    }

    if (scenario == DeniedRead || scenario == DeniedWrite) {
        QVERIFY(put(input, "template-value"));
        QVERIFY(put(output, "pack-value"));
        const bool denyRead = scenario == DeniedRead;
        const auto restricted = denyRead ? input : output;
#ifdef Q_OS_WIN
        // Deny read-data only on this disposable file. ReadOnly is not a read ACL.
        const auto native = QDir::toNativeSeparators(restricted);
        const auto tool = qEnvironmentVariable("SystemRoot") + "/System32/icacls.exe";
        if (denyRead) {
            if (QProcess::execute(tool, { native, "/deny", "*S-1-1-0:(RD)" }) != 0)
                QSKIP("Cannot set a file read-deny ACL on the temporary volume");
        } else {
            QVERIFY(SetFileAttributesW(native.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
        }
        auto restore = qScopeGuard([&] {
            if (denyRead)
                QProcess::execute(tool, { native, "/remove:d", "*S-1-1-0" });
            else
                SetFileAttributesW(native.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
        });
#else
        const auto permissions = QFile::permissions(restricted);
        QVERIFY(QFile::setPermissions(restricted, denyRead ? QFileDevice::WriteOwner : QFileDevice::ReadOwner));
        auto restore = qScopeGuard([&] { QFile::setPermissions(restricted, permissions); });
#endif
        QFile probe(restricted);
        if (probe.open(denyRead ? QIODevice::ReadOnly : QIODevice::ReadWrite))
            QSKIP("Effective permissions bypass this restriction");
        QVERIFY(QFileInfo::exists(restricted));
        task.applyTemplate();
        QCOMPARE(task.warnings().size(), 1);
        QCOMPARE(contents(output), QByteArray("pack-value"));
        QCOMPARE(contents(game + "/zz-safe"), QByteArray("safe-sibling"));
        return;
    }

    const bool junction = scenario == SourceJunction || scenario == OutputJunction || scenario == GameJunction;
    const bool directory = rootLink || scenario == OutputDirectory || scenario == OutputJunction;
    const auto link = rootLink ? game : scenario == SourceJunction ? input : output;
    if (scenario != SourceJunction)
        QVERIFY(put(input + (directory && !rootLink ? "/sentinel" : ""), "must-not-escape"));
    if (junction) {
#ifdef Q_OS_WIN
        QProcess mklink;
        mklink.setWorkingDirectory(temp.path());
        const QString name = scenario == SourceJunction ? "template\\blocked" : rootLink ? "stage\\minecraft" : "stage\\.minecraft\\blocked";
        mklink.start("cmd.exe", { "/d", "/c", "mklink", "/J", name, "outside" });
        if (!mklink.waitForFinished() || mklink.exitCode() != 0)
            QSKIP("Cannot create a junction on the temporary volume");
        QVERIFY(QFileInfo(link).isJunction());
#endif
    } else {
        const auto target = directory ? outside : scenario == DanglingOutput ? outside + "/missing" : sentinel;
        if (!linkTo(target, link, directory))
            QSKIP("Cannot create the destination symbolic link on this volume/account");
        QVERIFY(QFileInfo(link).isSymbolicLink());
    }
    task.applyTemplate();
    QCOMPARE(task.warnings().size(), 1);
    QCOMPARE(contents(sentinel), QByteArray("outside-original"));
    QCOMPARE(QDir(outside).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot), QStringList{ "sentinel" });
    QVERIFY(junction ? QFileInfo(link).isJunction() : QFileInfo(link).isSymbolicLink());
    if (!rootLink) {
        QCOMPARE(contents(game + "/zz-safe"), QByteArray("safe-sibling"));
        QVERIFY(!QFileInfo::exists(stage + "/minecraft"));
    } else {
        QVERIFY(!QFileInfo::exists(stage + "/.minecraft"));
    }
    if (scenario == SourceJunction)
        QVERIFY(!QFileInfo::exists(output) && !QFileInfo(output).isJunction());
}
