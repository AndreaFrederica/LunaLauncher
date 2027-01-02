#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <vector>

#include "luna_android_jre.h"
#include "platform/LaunchProcess.h"

namespace {
QString runtimeRootFor(const QString& program, const QProcessEnvironment& environment)
{
    const auto configured = environment.value(QStringLiteral("LUNA_ANDROID_JRE_ROOT"));
    if (!configured.isEmpty())
        return configured;

    QFileInfo info(program);
    if (info.isDir())
        return info.absoluteFilePath();

    // A normal Java installation points at <root>/bin/java. The JRE shim
    // accepts the root and locates lib/<abi>/jli/libjli.so itself.
    if (info.fileName().startsWith(QStringLiteral("java"), Qt::CaseInsensitive))
        return QDir(info.absolutePath()).absoluteFilePath(QStringLiteral(".."));
    return program;
}

class AndroidLaunchProcess final : public LaunchProcess {
   public:
    explicit AndroidLaunchProcess(QStringDecoder::Encoding, QObject* parent)
        : LaunchProcess(parent), m_pollTimer(new QTimer(this))
    {
        m_pollTimer->setInterval(50);
        connect(m_pollTimer, &QTimer::timeout, this, &AndroidLaunchProcess::poll);
    }

    void setProcessEnvironment(const QProcessEnvironment& environment) override { m_environment = environment; }
    void setWorkingDirectory(const QString& directory) override { m_workingDirectory = directory; }
    void setDetachable(bool) override {}

    void start(const QString& program, const QStringList& arguments) override
    {
        if (m_job != 0)
            return;

        QStringList jvmArguments = arguments;
        QString javaProgram = program;

        // Desktop wrappers are not Android executables. If one is configured,
        // recover the Java executable from the argument vector and ignore the
        // wrapper command while preserving the shared launch policy.
        if (!QFileInfo(javaProgram).fileName().startsWith(QStringLiteral("java"), Qt::CaseInsensitive)) {
            auto javaIt = std::find_if(jvmArguments.cbegin(), jvmArguments.cend(), [](const QString& value) {
                return QFileInfo(value).fileName().startsWith(QStringLiteral("java"), Qt::CaseInsensitive);
            });
            if (javaIt == jvmArguments.cend()) {
                fail(QStringLiteral("Android launch requires a Java runtime executable."));
                return;
            }
            javaProgram = *javaIt;
            jvmArguments = jvmArguments.mid(static_cast<int>(javaIt - jvmArguments.cbegin()) + 1);
            emit log({ tr("Android does not use desktop wrapper commands; the wrapper was skipped.") }, MessageLevel::Warning);
        }

        if (!m_workingDirectory.isEmpty())
            jvmArguments.prepend(QStringLiteral("-Duser.dir=") + m_workingDirectory);

        // Keep launcher failures inside the embedded JVM. EntryPoint emits
        // luna.exitCode on stderr and returns naturally instead of calling
        // System.exit, which would terminate the Android host Activity.
        jvmArguments.prepend(QStringLiteral("-Dluna.embedded=true"));

        // QProcess keeps argv[0] in the executable field. JLI_Launch receives
        // one combined vector and requires the Java launcher name at argv[0].
        if (jvmArguments.isEmpty() || jvmArguments.first().startsWith(QLatin1Char('-')))
            jvmArguments.prepend(QStringLiteral("java"));

        const auto root = runtimeRootFor(javaProgram, m_environment).toUtf8();
        std::vector<QByteArray> encoded;
        std::vector<const char*> values;
        const auto environmentList = m_environment.toStringList();
        std::vector<QByteArray> encodedEnvironment;
        std::vector<const char*> environmentValues;
        encoded.reserve(static_cast<size_t>(jvmArguments.size()));
        values.reserve(static_cast<size_t>(jvmArguments.size()));
        for (const auto& argument : jvmArguments) {
            encoded.push_back(argument.toUtf8());
            values.push_back(encoded.back().constData());
        }
        encodedEnvironment.reserve(static_cast<size_t>(environmentList.size()));
        environmentValues.reserve(static_cast<size_t>(environmentList.size()));
        for (const auto& entry : environmentList) {
            encodedEnvironment.push_back(entry.toUtf8());
            environmentValues.push_back(encodedEnvironment.back().constData());
        }
        m_job = luna_android_launch_jvm_async(root.constData(),
                                              static_cast<int>(values.size()),
                                              values.data(),
                                              static_cast<int>(environmentValues.size()),
                                              environmentValues.data());
        if (m_job == 0) {
            fail(QStringLiteral("Android JRE transport could not create a JVM job."));
            return;
        }
        m_embeddedExitCode = -1;
        m_state = Starting;
        emit stateChanged(m_state);
        m_pollTimer->start();
    }

    qint64 write(const QByteArray& data) override
    {
        if (m_job == 0)
            return 0;
        return luna_android_write_jvm(m_job, data.constData(), static_cast<size_t>(data.size()));
    }

    void kill() override
    {
        if (m_job == 0)
            return;
        luna_android_kill_jvm(m_job);
        m_pollTimer->stop();
        m_state = Aborted;
        emit log({ tr("Android JVM input closed by user.") }, MessageLevel::Error);
        emit stateChanged(m_state);
    }

    State state() const override { return m_state; }
    qint64 processId() const override { return m_job == 0 ? -1 : -m_job; }
    int exitCode() const override { return m_exitCode; }

   private:
    void poll()
    {
        drain(0, MessageLevel::StdOut, false);
        drain(1, MessageLevel::StdErr, false);
        int state = 0;
        int exitCode = -999;
        if (!luna_android_poll_jvm(m_job, &state, &exitCode)) {
            fail(QStringLiteral("Android JVM job disappeared."));
            return;
        }
        if (state == 2 && m_state == Starting) {
            m_state = Running;
            emit log({ tr("Android JVM transport is running (job %1).").arg(m_job) }, MessageLevel::Launcher);
            emit stateChanged(m_state);
        } else if (state == 3) {
            drain(0, MessageLevel::StdOut, true);
            drain(1, MessageLevel::StdErr, true);
            m_pollTimer->stop();
            m_exitCode = m_embeddedExitCode >= 0 ? m_embeddedExitCode : exitCode;
            m_state = exitCode == 0 ? Finished : Crashed;
            emit log({ tr("Android JVM transport exited with code %1.").arg(exitCode) },
                     exitCode == 0 ? MessageLevel::Launcher : MessageLevel::Error);
            emit stateChanged(m_state);
        }
    }

    void emitBuffered(QByteArray& pending, MessageLevel level, bool flush)
    {
        for (;;) {
            const auto newline = pending.indexOf('\n');
            if (newline < 0)
                break;
            auto line = pending.left(newline);
            pending.remove(0, newline + 1);
            if (line.endsWith('\r'))
                line.chop(1);
            parseEmbeddedExitCode(line);
            emit log({ QString::fromUtf8(line) }, level);
        }
        if (flush && !pending.isEmpty()) {
            if (pending.endsWith('\r'))
                pending.chop(1);
            parseEmbeddedExitCode(pending);
            emit log({ QString::fromUtf8(pending) }, level);
            pending.clear();
        }
    }

    void parseEmbeddedExitCode(const QByteArray& line)
    {
        constexpr auto marker = "luna.exitCode=";
        if (!line.startsWith(marker))
            return;
        bool ok = false;
        const auto value = QString::fromUtf8(line.mid(static_cast<int>(sizeof(marker) - 1))).toInt(&ok);
        if (ok && value >= 0)
            m_embeddedExitCode = value;
    }

    void drain(int channel, MessageLevel level, bool flush)
    {
        char buffer[4096];
        for (;;) {
            const int count = luna_android_read_jvm(m_job, channel, buffer, sizeof(buffer));
            if (count <= 0)
                break;
            auto& pending = channel == 0 ? m_stdout : m_stderr;
            pending.append(buffer, count);
            emitBuffered(pending, level, false);
        }
        if (flush)
            emitBuffered(channel == 0 ? m_stdout : m_stderr, level, true);
    }

    void fail(const QString& reason)
    {
        m_pollTimer->stop();
        m_state = FailedToStart;
        emit log({ reason }, MessageLevel::Fatal);
        emit stateChanged(m_state);
    }

    QTimer* m_pollTimer;
    QProcessEnvironment m_environment;
    QString m_workingDirectory;
    long long m_job = 0;
    int m_exitCode = -999;
    State m_state = NotRunning;
    QByteArray m_stdout;
    QByteArray m_stderr;
    int m_embeddedExitCode = -1;
};
}  // namespace

std::unique_ptr<LaunchProcess> createLaunchProcess(QStringDecoder::Encoding outputEncoding, QObject* parent)
{
    return std::make_unique<AndroidLaunchProcess>(outputEncoding, parent);
}
