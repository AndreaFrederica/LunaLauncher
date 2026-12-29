#include "JVisualVM.h"

#include <QDir>
#include <QProcess>
#include <QStandardPaths>

#include "BaseInstance.h"
#include "launch/LaunchTask.h"
#include "settings/SettingsObject.h"
#include "settings/DeferredDefault.h"

class JVisualVM : public BaseProfiler {
    Q_OBJECT
   public:
    JVisualVM(SettingsObject* settings, BaseInstance* instance, QObject* parent = 0);

   protected:
    void beginProfilingImpl(LaunchTask* process);
};

JVisualVM::JVisualVM(SettingsObject* settings, BaseInstance* instance, QObject* parent) : BaseProfiler(settings, instance, parent) {}

void JVisualVM::beginProfilingImpl(LaunchTask* process)
{
    if (m_profilerProcess)
        return;
    auto* profiler = new QProcess(this);
    m_profilerProcess = profiler;
    QStringList profilerArgs = { "--openpid", QString::number(process->pid()) };
    auto programPath = globalSettings->get("JVisualVMPath").toString();

    profiler->setArguments(profilerArgs);
    profiler->setProgram(programPath);

    connect(profiler, &QProcess::started, this, [this, profiler] {
        if (m_profilerProcess == profiler)
            emit readyToLaunch(tr("VisualVM started"));
    });
    connect(profiler, &QProcess::errorOccurred, this, [this, profiler](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_profilerProcess != profiler)
            return;
        m_profilerProcess = nullptr;
        profiler->deleteLater();
        emit abortLaunch(tr("VisualVM failed to start: %1").arg(profiler->errorString()));
    });
    connect(profiler, &QProcess::finished, this, [this, profiler](int, QProcess::ExitStatus status) {
        if (m_profilerProcess != profiler)
            return;
        m_profilerProcess = nullptr;
        profiler->deleteLater();
        if (status == QProcess::CrashExit)
            emit abortLaunch(tr("Profiler aborted"));
    });
    profiler->start();
}

void JVisualVMFactory::registerSettings(SettingsObject* settings)
{
    settings->registerSetting("JVisualVMPath", QVariant::fromValue(DeferredDefault{ []() -> QVariant {
        static const QString path = [] {
            const auto legacy = QStandardPaths::findExecutable("jvisualvm");
            return legacy.isNull() ? QStandardPaths::findExecutable("visualvm") : legacy;
        }();
        return path;
    } }));
    globalSettings = settings;
}

BaseExternalTool* JVisualVMFactory::createTool(BaseInstance* instance, QObject* parent)
{
    return new JVisualVM(globalSettings, instance, parent);
}

bool JVisualVMFactory::check(QString* error)
{
    return check(globalSettings->get("JVisualVMPath").toString(), error);
}

bool JVisualVMFactory::check(const QString& path, QString* error)
{
    if (path.isEmpty()) {
        *error = QObject::tr("Empty path");
        return false;
    }
    QFileInfo finfo(path);
    if (!finfo.isFile() || !finfo.isExecutable() || !finfo.fileName().contains("visualvm", Qt::CaseInsensitive)) {
        *error = QObject::tr("Invalid path to VisualVM");
        return false;
    }
    return true;
}

#include "JVisualVM.moc"
