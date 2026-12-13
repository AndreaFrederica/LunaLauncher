#include <QTest>
#include <QProcess>

#include <Commandline.h>

class CommandlineTest : public QObject {
    Q_OBJECT
   private slots:
    void test_processExpandsAfterSplitting()
    {
        QProcessEnvironment env;
        env.insert("ROOT", QStringLiteral("C:/Game Data"));
        const QStringList expected{ "C:/Game Data/bin", "-Ddir=C:/Game Data", "$MISSING" };
        QCOMPARE(Commandline::process("${ROOT}/bin\t-Ddir=$ROOT $MISSING", env), expected);
    }

    void test_serverArgumentsRoundTrip()
    {
        const QStringList original{ "-jar", "C:\\Game Data\\server.jar", "say \"hi\"", "a\tb", "a\"b", "C:\\folder with space\\" };
        QStringList encoded;
        for (const auto& arg : original)
            encoded.append(Commandline::quoteForSplitCommand(arg));
        QCOMPARE(QProcess::splitCommand(encoded.join(' ')), original);
    }

    void test_splitArgs_data()
    {
        QTest::addColumn<QString>("args");
        QTest::addColumn<QStringList>("expected");

        QTest::newRow("plain arguments") << "a b c" << QStringList{ "a", "b", "c" };
        QTest::newRow("quoted argument with spaces") << "a \"b c\" d" << QStringList{ "a", "b c", "d" };
        QTest::newRow("windows path without quotes") << "-Dorg.lwjgl.glfw.libname=C:\\Users\\user\\glfw3.dll"
                                                     << QStringList{ "-Dorg.lwjgl.glfw.libname=C:\\Users\\user\\glfw3.dll" };
        QTest::newRow("windows path in quotes keeps backslashes")
            << "-Dorg.lwjgl.glfw.libname=\"C:\\Users\\test user\\glfw3.dll\""
            << QStringList{ "-Dorg.lwjgl.glfw.libname=C:\\Users\\test user\\glfw3.dll" };
        QTest::newRow("fully quoted argument keeps backslashes")
            << "\"-Dorg.lwjgl.glfw.libname=C:\\Users\\test user\\glfw3.dll\""
            << QStringList{ "-Dorg.lwjgl.glfw.libname=C:\\Users\\test user\\glfw3.dll" };
        QTest::newRow("windows path in single quotes keeps backslashes")
            << "-Dfoo='C:\\Users\\test user\\glfw3.dll'" << QStringList{ "-Dfoo=C:\\Users\\test user\\glfw3.dll" };
        QTest::newRow("apostrophe within word") << "O'Brien next" << QStringList{ "O'Brien", "next" };
        QTest::newRow("quoted directory with trailing separator")
            << R"("C:\Demo Folder\" next)" << QStringList{ "C:\\Demo Folder\\", "next" };
        QTest::newRow("escaped quotes") << "-Dfoo=\"say \\\"hi\\\" now\"" << QStringList{ "-Dfoo=say \"hi\" now" };
        QTest::newRow("double backslash in quotes collapses")
            << "-Dfoo=\"C:\\\\path\\\\file.dll\"" << QStringList{ "-Dfoo=C:\\path\\file.dll" };
    }
    void test_splitArgs()
    {
        QFETCH(QString, args);
        QFETCH(QStringList, expected);

        QCOMPARE(Commandline::splitArgs(args), expected);
    }
};

QTEST_GUILESS_MAIN(CommandlineTest)
#include "Commandline_test.moc"
