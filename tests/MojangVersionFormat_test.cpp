#include "Json.h"
#include <QTemporaryDir>
#include <QDebug>
#include <QTest>

#include <minecraft/MojangVersionFormat.h>

class MojangVersionFormatTest : public QObject {
    Q_OBJECT

    static void checkRoundTrip(const QString& source)
    {
        QTemporaryDir output;
        QVERIFY(output.isValid());
        const auto doc = Json::requireDocument(source);
        const auto versionResult = MojangVersionFormat::versionFileFromJson(doc, source);
        if (!versionResult) QFAIL(qPrintable(versionResult.error()));
        const auto& version = *versionResult;
        QVERIFY(version);
        const auto path = output.filePath("roundtrip.json");
        Json::write(MojangVersionFormat::versionFileToJson(version), path);
        QCOMPARE(Json::requireDocument(path).toJson(), doc.toJson());
    }

   private slots:
    void test_Through_Simple()
    {
        checkRoundTrip(QFINDTESTDATA("testdata/Libraries/1.9-simple.json"));
    }

    void test_Through()
    {
        checkRoundTrip(QFINDTESTDATA("testdata/Libraries/1.9.json"));
    }
};

QTEST_GUILESS_MAIN(MojangVersionFormatTest)

#include "MojangVersionFormat_test.moc"
