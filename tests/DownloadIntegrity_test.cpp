// SPDX-License-Identifier: GPL-3.0-only
/*
 *  LunaLauncher - Minecraft Launcher
 *
 *  Tests for the download integrity plumbing and the cdn.modrinth.com
 *  mirror override that the blocked-mod Modrinth fallback relies on.
 */

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QBuffer>
#include <QTemporaryDir>
#include <QTest>

#include "BuildConfig.h"
#include "modplatform/ModApiMirror.h"
#include "settings/INISettingsObject.h"
#include "minecraft/MirrorDownload.h"
#include "net/Request.h"
#include "net/ByteArraySink.h"
#include "net/HttpMetaCache.h"

class DownloadIntegrityTest : public QObject {
    Q_OBJECT

   private slots:
    void sizeOnlyValidatorResetsBetweenSources()
    {
        Net::ByteArraySink sink;
        sink.setExpectedSize(4);
        QVERIFY(sink.hasValidators());
        QBuffer input;
        input.setData("abc");
        QVERIFY(input.open(QIODevice::ReadOnly));
        const auto shortRead = sink.validateExternalData(input);
        QVERIFY(!shortRead.has_value());
        QVERIFY(shortRead.error().contains("size mismatch"));
        input.close();
        input.setData("abcd");
        QVERIFY(input.open(QIODevice::ReadOnly));
        QVERIFY(sink.validateExternalData(input).has_value());
    }

    void artifactCacheIsOptInAndTemporaryFilesAreNotIndexed()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        QString temporary;
        {
            HttpMetaCache cache(data.filePath("index.json"));
            cache.addBase("ATLauncherPacks", data.filePath("downloads"));
            auto entry = cache.resolveEntry("ATLauncherPacks", "fixture.jar");
            temporary = entry->getFullPath();
            QVERIFY(!temporary.startsWith(data.path()));
            QVERIFY(QDir().mkpath(QFileInfo(temporary).absolutePath()));
            QFile file(temporary);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("installed payload");
            file.close();
            entry->setStale(false);
            QVERIFY(cache.updateEntry(entry));
            QCOMPARE(cache.entryCount(), 0);
            cache.SaveNow();
            QVERIFY(!cache.getEntry("ATLauncherPacks", "fixture.jar"));
            QVERIFY(QFileInfo::exists(temporary)); // Still available for install copy/extract.
        }
        QVERIFY(!QFileInfo::exists(temporary));
        QVERIFY(!QFileInfo::exists(data.filePath("downloads/fixture.jar")));
    }

    void enabledArtifactCacheReusesFilesAndKeepsRuntimeSeparate()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        HttpMetaCache cache(data.filePath("index.json"));
        cache.addBase("ATLauncherPacks", data.filePath("downloads"));
        cache.addBase("libraries", data.filePath("libraries"));
        cache.addBase("meta", data.filePath("meta"));
        cache.setCacheDownloadArtifacts(true);
        for (const auto& base : { QString("ATLauncherPacks"), QString("libraries"), QString("meta") }) {
            const auto name = base == "meta" ? "index.json" : "fixture.jar";
            auto entry = cache.resolveEntry(base, name);
            const auto path = entry->getFullPath();
            QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("payload"); file.close();
            entry->setMD5Sum(QCryptographicHash::hash("payload", QCryptographicHash::Md5).toHex());
            entry->setLocalChangedTimestamp(QFileInfo(path).lastModified().toMSecsSinceEpoch());
            entry->makeEternal(true);
            entry->setStale(false);
            QVERIFY(cache.updateEntry(entry));
        }
        QCOMPARE(cache.entryCount("metadata"), 1);
        QCOMPARE(cache.entryCount("artifacts"), 1);
        QCOMPARE(cache.entryCount("runtime"), 1);
        QVERIFY(!cache.resolveEntry("ATLauncherPacks", "fixture.jar")->isStale());
        cache.setCacheDownloadArtifacts(false);
        QVERIFY(cache.resolveEntry("ATLauncherPacks", "fixture.jar")->getFullPath() != data.filePath("downloads/fixture.jar"));
        QVERIFY(cache.resolveEntry("libraries", "fixture.jar")->getFullPath() == data.filePath("libraries/fixture.jar"));
        QVERIFY(cache.evictKind("metadata"));
        QVERIFY(QFileInfo::exists(data.filePath("downloads/fixture.jar")));
        QVERIFY(QFileInfo::exists(data.filePath("libraries/fixture.jar")));
        QVERIFY(cache.evictKind("artifacts"));
        QVERIFY(!QFileInfo::exists(data.filePath("downloads/fixture.jar")));
        QVERIFY(QFileInfo::exists(data.filePath("libraries/fixture.jar")));
    }

    void rewritesModrinthCdn()
    {
        MirrorDownload::ResolvedMirror mirror;
        mirror.modrinthCdnBase = QStringLiteral("https://mirror.example.com/");

        const QString url = QStringLiteral("https://cdn.modrinth.com/data/LUwpuw0l/versions/ZXbjpM6f/YARCF-0.14%281.12.2%29.jar");
        QCOMPARE(MirrorDownload::rewriteUrl(url, mirror),
                 QStringLiteral("https://mirror.example.com/data/LUwpuw0l/versions/ZXbjpM6f/YARCF-0.14%281.12.2%29.jar"));
    }

    void leavesCurseForgeCdnAlone()
    {
        MirrorDownload::ResolvedMirror mirror;
        mirror.modrinthCdnBase = QStringLiteral("https://mirror.example.com/");

        const QString url = QStringLiteral("https://mediafilez.forgecdn.net/files/3310/627/YARCF-0.14.jar");
        QCOMPARE(MirrorDownload::rewriteUrl(url, mirror), url);
    }

    void doesNotMatchLookalikeHost()
    {
        MirrorDownload::ResolvedMirror mirror;
        mirror.modrinthCdnBase = QStringLiteral("https://mirror.example.com/");

        const QString url = QStringLiteral("https://cdn.modrinth.com.evil.example/data/x.jar");
        QCOMPARE(MirrorDownload::rewriteUrl(url, mirror), url);
    }

    void keepsUrlWhenNoOverrideIsConfigured()
    {
        MirrorDownload::ResolvedMirror mirror;
        const QString url = QStringLiteral("https://cdn.modrinth.com/data/x.jar");
        QCOMPARE(MirrorDownload::rewriteUrl(url, mirror), url);
    }

    void acceptsMatchingChecksum()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, "payload.bin", "hello world\n");

        auto dl = Net::Request::makeFile(QUrl(), QString());
        dl->setExpectedIntegrity(QStringLiteral("sha1"), sha1("hello world\n"), 12);

        QString error;
        QVERIFY2(dl->verifyFileIntegrity(path, &error), qPrintable(error));
    }

    void rejectsWrongChecksum()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, "payload.bin", "hello world\n");

        auto dl = Net::Request::makeFile(QUrl(), QString());
        dl->setExpectedIntegrity(QStringLiteral("sha1"), QStringLiteral("0000000000000000000000000000000000000000"), 12);

        QString error;
        QVERIFY(!dl->verifyFileIntegrity(path, &error));
        QVERIFY(error.contains(QStringLiteral("mismatch")));
    }

    void rejectsWrongSize()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, "payload.bin", "hello world\n");

        auto dl = Net::Request::makeFile(QUrl(), QString());
        dl->setExpectedIntegrity(QStringLiteral("sha1"), sha1("hello world\n"), 999);

        QString error;
        QVERIFY(!dl->verifyFileIntegrity(path, &error));
        QVERIFY(error.contains(QStringLiteral("size mismatch")));
    }

    void rejectsMissingFile()
    {
        auto dl = Net::Request::makeFile(QUrl(), QString());
        dl->setExpectedIntegrity(QStringLiteral("sha1"), sha1("anything"), 8);

        QString error;
        QVERIFY(!dl->verifyFileIntegrity(QStringLiteral("does-not-exist.bin"), &error));
        QVERIFY(!error.isEmpty());
    }

    void ignoresUnknownHashType()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, "payload.bin", "hello world\n");

        auto dl = Net::Request::makeFile(QUrl(), QString());
        dl->setExpectedIntegrity(QStringLiteral("crc32"), QStringLiteral("deadbeef"), -1);

        QString error;
        QVERIFY2(dl->verifyFileIntegrity(path, &error), qPrintable(error));
    }

    void mirrorCircuitBreakerDeprioritizesFailingHostAndRecoversOnSuccess()
    {
        MirrorDownload::resetHealthState();
        MirrorDownload::ResolvedMirror mirror;
        mirror.modrinthCdnBase = QStringLiteral("https://mirror.example.com/");

        const QString officialUrl = QStringLiteral("https://cdn.modrinth.com/data/x.jar");
        const QString mirroredUrl = QStringLiteral("https://mirror.example.com/data/x.jar");

        auto urls = MirrorDownload::downloadUrls(officialUrl, mirror);
        QCOMPARE(urls.size(), 2);
        QCOMPARE(urls.at(0), mirroredUrl);
        QCOMPARE(urls.at(1), officialUrl);

        // First severe failure does not open the circuit yet.
        MirrorDownload::reportFailure(mirroredUrl, 503, false);
        QVERIFY(!MirrorDownload::isCircuitOpen(mirroredUrl));

        // Second severe failure (e.g. checksum mismatch) trips the circuit.
        MirrorDownload::reportFailure(mirroredUrl, 200, true);
        QVERIFY(MirrorDownload::isCircuitOpen(mirroredUrl));

        urls = MirrorDownload::downloadUrls(officialUrl, mirror);
        QCOMPARE(urls.size(), 2);
        QCOMPARE(urls.at(0), officialUrl);
        QCOMPARE(urls.at(1), mirroredUrl);

        // A subsequent success closes the circuit and restores mirror priority.
        MirrorDownload::reportSuccess(mirroredUrl);
        QVERIFY(!MirrorDownload::isCircuitOpen(mirroredUrl));
        urls = MirrorDownload::downloadUrls(officialUrl, mirror);
        QCOMPARE(urls.at(0), mirroredUrl);

        MirrorDownload::resetHealthState();
    }

    void mirrorCircuitBreakerThresholdDiffersForOrdinaryErrors()
    {
        MirrorDownload::resetHealthState();
        const QString url = QStringLiteral("https://bmclapi2.bangbang93.com/assets/ab/abcdef");

        MirrorDownload::reportFailure(url, 404, false);
        MirrorDownload::reportFailure(url, 404, false);
        QVERIFY(!MirrorDownload::isCircuitOpen(url));

        MirrorDownload::reportFailure(url, 404, false);
        QVERIFY(MirrorDownload::isCircuitOpen(url));

        MirrorDownload::resetHealthState();
    }

    void modApiMirrorOfficialFallbackAndCircuitBreaker()
    {
        MirrorDownload::resetHealthState();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        INISettingsObject settings(dir.filePath("test.cfg"));
        settings.registerSetting("ModrinthMirror", ModApiMirror::MCIM);
        settings.registerSetting("ModrinthMirrorURL", QString());
        settings.registerSetting("CurseForgeMirror", ModApiMirror::MCIM);
        settings.registerSetting("CurseForgeMirrorURL", QString());

        const QUrl modrinthMirrored(QStringLiteral("https://mod.mcimirror.top/modrinth/v2/search?query=sodium"));
        const QUrl modrinthOfficial(BuildConfig.MODRINTH_PROD_URL + QStringLiteral("/search?query=sodium"));
        QCOMPARE(ModApiMirror::officialFallbackUrl(modrinthMirrored, &settings), modrinthOfficial);
        QVERIFY(!ModApiMirror::officialFallbackUrl(QUrl("https://mod.mcimirror.top/modrinth/v2/net.minecraftforge/47.4.20.json"), &settings).isValid());

        const QUrl curseMirrored(QStringLiteral("https://mod.mcimirror.top/curseforge/v1/mods/123"));
        const QUrl curseOfficial(BuildConfig.FLAME_BASE_URL + QStringLiteral("/mods/123"));
        QCOMPARE(ModApiMirror::officialFallbackUrl(curseMirrored, &settings), curseOfficial);

        // Healthy mirror: mirror stays primary, official is configured as fallback.
        auto [reqHealthy, bufHealthy] = Net::Request::makeByteArray(modrinthMirrored);
        Q_UNUSED(bufHealthy)
        ModApiMirror::configureFallback(reqHealthy.get(), &settings);
        QCOMPARE(reqHealthy->url(), modrinthMirrored);
        QCOMPARE(reqHealthy->fallbackUrl(), modrinthOfficial);

        // Circuit-broken mirror: official becomes primary, mirror becomes fallback.
        MirrorDownload::reportFailure(modrinthMirrored.toString(), 502, false);
        MirrorDownload::reportFailure(modrinthMirrored.toString(), 502, false);
        QVERIFY(MirrorDownload::isCircuitOpen(modrinthMirrored.toString()));

        auto [reqBroken, bufBroken] = Net::Request::makeByteArray(modrinthMirrored);
        Q_UNUSED(bufBroken)
        ModApiMirror::configureFallback(reqBroken.get(), &settings);
        QCOMPARE(reqBroken->url(), modrinthOfficial);
        QCOMPARE(reqBroken->fallbackUrl(), modrinthMirrored);

        MirrorDownload::resetHealthState();
    }

    void http2HostDowngradeCacheWorks()
    {
        Net::Request::resetHttp2HostCache();
        const QUrl urlA(QStringLiteral("https://Mirror.Example.COM/assets/a"));
        const QUrl urlB(QStringLiteral("https://mirror.example.com/assets/b"));
        const QUrl urlOtherPort(QStringLiteral("https://mirror.example.com:8443/assets/b"));

        QVERIFY(!Net::Request::isHttp2DisabledForHost(urlA));
        Net::Request::disableHttp2ForHost(urlA);
        QVERIFY(Net::Request::isHttp2DisabledForHost(urlB));
        QVERIFY(!Net::Request::isHttp2DisabledForHost(urlOtherPort));

        Net::Request::resetHttp2HostCache();
        QVERIFY(!Net::Request::isHttp2DisabledForHost(urlB));
    }

   private:
    static QString writeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& contents)
    {
        const QString path = QDir(dir.path()).absoluteFilePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            return {};
        file.write(contents);
        file.close();
        return path;
    }

    static QString sha1(const QByteArray& data)
    {
        return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex());
    }
};

QTEST_GUILESS_MAIN(DownloadIntegrityTest)

#include "DownloadIntegrity_test.moc"
