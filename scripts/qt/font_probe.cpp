#include <QtCore/QElapsedTimer>
#include <QtCore/QStandardPaths>
#include <QtCore/QLoggingCategory>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontInfo>
#include <QtGui/QTextLayout>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>
#include <windows.h>
#include <psapi.h>
#include <cstdio>

static int populated;
static bool indexedCandidate;
static void message(QtMsgType, const QMessageLogContext &, const QString &s)
{
    if (s.startsWith("DirectWrite indexed candidates"))
        indexedCandidate = !s.endsWith(" 0");
    if (s.contains("DirectWrite coverage") || s.contains("DirectWrite scalar"))
        printf("%s\n", qPrintable(s));
    if (s.startsWith("Populate family:"))
        ++populated;
}

static void report(const char *label, const QElapsedTimer &timer)
{
    PROCESS_MEMORY_COUNTERS_EX mem{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mem), sizeof(mem));
    printf("%s: %lld ms, %llu KiB private, %llu KiB working set, %d families\n", label,
           timer.elapsed(), mem.PrivateUsage / 1024, mem.WorkingSetSize / 1024, populated);
}

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    app.setApplicationName(qEnvironmentVariable("LUNA_PROBE_NAME", "LunaFontProbe"));
    QLoggingCategory::setFilterRules("qt.qpa.fonts.debug=true");
    qInstallMessageHandler(message);
    QElapsedTimer timer;
    timer.start();
    QWidget widget;
    const QString mode = app.arguments().value(1);
    QFont font;
    if (mode == "fluent") {
        app.setStyleSheet(R"(QWidget {font-family: "Segoe UI Variable Text Semibold", "Segoe UI", "Sarasa Mono SC",serif;})");
        widget.ensurePolished();
        font = widget.font();
        if (font.families().size() != 4)
            return 1;
    } else if (mode == "missing") {
        font.setFamilies({"Luna Nonexistent Family", "Segoe UI"});
    } else if (mode == "duplicate") {
        font.setFamilies({"Segoe UI", "Segoe UI"});
    } else {
        font.setFamilies({"Segoe UI", "Arial"});
    }
    if (QFontMetrics(font).height() <= 0)
        return 2;
    const auto resolved = QFontInfo(font).family();
    report(qPrintable(mode + " -> " + resolved), timer);
    if (mode != "fluent" && resolved != "Segoe UI")
        return 3;
    if (populated == 0 || populated > 16)
        return 4;
    if (mode != "fluent")
        return 0;

    // Use only installed fallback fonts. A clean Windows image may lack CJK fonts.
    const bool sarasa = QFontDatabase::hasFamily("Sarasa Mono SC");
    const bool cjk = sarasa || QFontDatabase::hasFamily("SimSun");
    for (bool context : {false, true}) {
        if (context)
            font.setStyleStrategy(QFont::ContextFontMerging);
        QTextLayout layout(cjk ? QStringLiteral("Luna \u4e2d\u6587") : QStringLiteral("Luna"), font);
        layout.beginLayout();
        layout.createLine().setLineWidth(1000);
        layout.endLayout();
        const auto runs = layout.glyphRuns();
        bool usedSarasa = false;
        if (runs.isEmpty())
            return 5;
        for (const auto &run : runs) {
            const auto family = run.rawFont().familyName();
            printf("  %s (%lld glyphs)\n", qPrintable(family), run.glyphIndexes().size());
            usedSarasa |= family == "Sarasa Mono SC";
            if (!run.rawFont().isValid() || run.glyphIndexes().contains(0))
                return 6;
        }
        if (sarasa && resolved == "Segoe UI" && !usedSarasa)
            return 7;
    }
    report("layout", timer);
    if (populated > 32)
        return 8;
    // A real miss followed by a private-use glyph must not disable later fallback.
    const QFontMetrics metrics(font);
    const auto before = metrics.horizontalAdvance(QStringLiteral("Luna"));
    printf("cache=%s\n", qPrintable(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)));
    timer.restart();
    const bool missing = !metrics.inFontUcs4(0x10fffd);
    report("indexed fallback", timer);
    timer.restart();
    for (int i = 0; i < 100; ++i)
        if (metrics.inFontUcs4(0x10fffd))
            return 11;
    report("100 repeats", timer);
    if (populated > 64)
        return 12;
    for (uint c : {0xe000u, 0xf013u, 0x31350u, 0x20000u}) {
        const bool available = metrics.inFontUcs4(c);
        printf("U+%X available=%d\n", c, available);
        if (!available)
            continue;
        const char32_t scalar = c;
        QTextLayout layout(QString::fromUcs4(&scalar, 1), font);
        layout.beginLayout();
        layout.createLine().setLineWidth(1000);
        layout.endLayout();
        const auto runs = layout.glyphRuns();
        if (runs.isEmpty() || runs.first().glyphIndexes().isEmpty() || runs.first().glyphIndexes().contains(0))
            return 13;
        printf("  %s\n", qPrintable(runs.first().rawFont().familyName()));
    }
    report("additional glyphs", timer);
    QFont plain;
    plain.setFamilies({"Segoe UI", "Arial"});
    const QFontMetrics plainMetrics(plain);
    for (uint c = 0xe000; c <= 0xe0ff; ++c) {
        indexedCandidate = false;
        if (plainMetrics.inFontUcs4(c) && indexedCandidate) {
            printf("Indexed private-use glyph U+%X resolved\n", c);
            break;
        }
    }
    if (!missing || metrics.horizontalAdvance(QStringLiteral("Luna")) != before)
        return 9;
    PROCESS_MEMORY_COUNTERS_EX mem{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mem), sizeof(mem))
        || mem.PrivateUsage > 256ull * 1024 * 1024)
        return 10;
    return 0;
}
