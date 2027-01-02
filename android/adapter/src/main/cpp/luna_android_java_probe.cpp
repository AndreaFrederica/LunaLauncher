#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <vector>

#include "luna_android_jre.h"
#include "platform/JavaProbe.h"

namespace {
QString runtimeRootFor(const QString& program, const QProcessEnvironment& environment)
{
    const auto configured = environment.value(QStringLiteral("LUNA_ANDROID_JRE_ROOT"));
    if (!configured.isEmpty())
        return configured;
    QFileInfo info(program);
    if (info.isDir())
        return info.absoluteFilePath();
    if (info.fileName().startsWith(QStringLiteral("java"), Qt::CaseInsensitive))
        return QDir(info.absolutePath()).absoluteFilePath(QStringLiteral(".."));
    return program;
}

class AndroidJavaProbe final : public JavaProbe {
   public:
    explicit AndroidJavaProbe(QObject* parent) : JavaProbe(parent), m_timer(new QTimer(this))
    {
        m_timer->setInterval(25);
        connect(m_timer, &QTimer::timeout, this, &AndroidJavaProbe::poll);
    }

    void start(const QString& program, const QStringList& arguments, const QProcessEnvironment& environment) override
    {
        if (m_job != 0)
            return;
        const bool javaCheckInvocation = std::any_of(arguments.cbegin(), arguments.cend(), [](const QString& argument) {
            return argument.endsWith(QStringLiteral("JavaCheck.jar"), Qt::CaseInsensitive);
        });
        const auto root = runtimeRootFor(program, environment).toUtf8();
        if (javaCheckInvocation) {
            // JavaCheck only reports immutable runtime metadata. Running its
            // jar through embedded JLI can terminate the host, so read the
            // JRE's standard `release` file and return the same protocol.
            const auto rootPath = QString::fromUtf8(root);
            QTimer::singleShot(0, this, [this, rootPath] {
                QFile release(QDir(rootPath).filePath(QStringLiteral("release")));
                if (!release.open(QIODevice::ReadOnly | QIODevice::Text)) {
                    emit failed(QStringLiteral("Android JRE release metadata could not be read."));
                    return;
                }
                const auto text = QString::fromUtf8(release.readAll());
                const QRegularExpression assignment(QStringLiteral("^([A-Z_]+)=\\\"([^\\\"]*)\\\"$"));
                QString version;
                QString runtimeVersion;
                QString vendor;
                for (const auto& line : text.split('\n', Qt::SkipEmptyParts)) {
                    const auto match = assignment.match(line.trimmed());
                    if (!match.hasMatch())
                        continue;
                    if (match.captured(1) == QStringLiteral("JAVA_VERSION"))
                        version = match.captured(2);
                    else if (match.captured(1) == QStringLiteral("JAVA_RUNTIME_VERSION"))
                        runtimeVersion = match.captured(2);
                    else if (match.captured(1) == QStringLiteral("IMPLEMENTOR"))
                        vendor = match.captured(2);
                }
                if (!runtimeVersion.isEmpty())
                    version = runtimeVersion;
                if (version.isEmpty() || vendor.isEmpty()) {
                    emit failed(QStringLiteral("Android JRE release metadata is incomplete."));
                    return;
                }
                emit output(QByteArray("os.arch=") + QSysInfo::currentCpuArchitecture().toUtf8() + '\n', false);
                emit output(QByteArray("java.version=") + version.toUtf8() + '\n', false);
                emit output(QByteArray("java.vendor=") + vendor.toUtf8() + '\n', false);
                emit finished(0, false);
            });
            return;
        }
        // QProcess receives the executable separately, while JLI_Launch
        // expects argv[0] to contain the Java launcher name. Shared
        // JavaChecker is handled above from release metadata; this path is
        // reserved for real JVM probes and launch commands.
        QStringList launchArguments = arguments;
        if (launchArguments.isEmpty() || launchArguments.first().startsWith(QLatin1Char('-')))
            launchArguments.prepend(QStringLiteral("java"));
        const auto environmentList = environment.toStringList();
        std::vector<QByteArray> encodedArguments;
        std::vector<const char*> argumentValues;
        std::vector<QByteArray> encodedEnvironment;
        std::vector<const char*> environmentValues;
        encodedArguments.reserve(static_cast<size_t>(launchArguments.size()));
        argumentValues.reserve(static_cast<size_t>(launchArguments.size()));
        for (const auto& argument : launchArguments) {
            encodedArguments.push_back(argument.toUtf8());
            argumentValues.push_back(encodedArguments.back().constData());
        }
        encodedEnvironment.reserve(static_cast<size_t>(environmentList.size()));
        environmentValues.reserve(static_cast<size_t>(environmentList.size()));
        for (const auto& entry : environmentList) {
            encodedEnvironment.push_back(entry.toUtf8());
            environmentValues.push_back(encodedEnvironment.back().constData());
        }
        m_job = luna_android_launch_jvm_async(root.constData(),
                                              static_cast<int>(argumentValues.size()),
                                              argumentValues.data(),
                                              static_cast<int>(environmentValues.size()),
                                              environmentValues.data());
        if (m_job == 0) {
            emit failed(QStringLiteral("Android JRE transport could not create a Java probe job."));
            return;
        }
        m_timer->start();
    }

    void kill() override
    {
        if (m_job == 0)
            return;
        luna_android_kill_jvm(m_job);
        m_timer->stop();
        m_job = 0;
    }

   private:
    void drain(int channel, bool standardError)
    {
        char buffer[4096];
        for (;;) {
            const int count = luna_android_read_jvm(m_job, channel, buffer, sizeof(buffer));
            if (count <= 0)
                return;
            emit output(QByteArray(buffer, count), standardError);
        }
    }

    void poll()
    {
        if (m_job == 0)
            return;
        drain(0, false);
        drain(1, true);
        int state = 0;
        int exitCode = -999;
        if (!luna_android_poll_jvm(m_job, &state, &exitCode)) {
            m_timer->stop();
            m_job = 0;
            emit failed(QStringLiteral("Android Java probe job disappeared."));
            return;
        }
        if (state == 3) {
            // The worker closes its write ends before publishing finished;
            // one final drain collects the tail of both streams.
            drain(0, false);
            drain(1, true);
            m_timer->stop();
            // Negative values are transport failures from the adapter (for
            // example a missing libjli.so), rather than a normal Java exit.
            const bool crashed = exitCode < 0;
            m_job = 0;
            emit finished(exitCode, crashed);
        }
    }

    QTimer* m_timer;
    long long m_job = 0;
};
}  // namespace

std::unique_ptr<JavaProbe> createJavaProbe(QObject* parent)
{
    return std::make_unique<AndroidJavaProbe>(parent);
}
