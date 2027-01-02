#pragma once

#include <QObject>
#include <QProcessEnvironment>
#include <QStringDecoder>

#include <memory>

#include "MessageLevel.h"

/**
 * Process-shaped launch transport shared by the desktop launcher and Android.
 *
 * Desktop uses QProcess through LoggedProcess. Android supplies the same
 * signals and operations from its adapter/JRE bridge. Keeping this contract
 * free of Android and Qt Activity types lets LaunchTask/Application stay
 * identical on both targets.
 */
class LaunchProcess : public QObject {
    Q_OBJECT

   public:
    enum State { NotRunning, Starting, FailedToStart, Running, Finished, Crashed, Aborted };
    Q_ENUM(State)

    explicit LaunchProcess(QObject* parent = nullptr) : QObject(parent) {}
    ~LaunchProcess() override = default;

    virtual void setProcessEnvironment(const QProcessEnvironment& environment) = 0;
    virtual void setWorkingDirectory(const QString& directory) = 0;
    virtual void setDetachable(bool detachable) = 0;
    virtual void start(const QString& program, const QStringList& arguments) = 0;
    virtual qint64 write(const QByteArray& data) = 0;
    virtual void kill() = 0;
    virtual State state() const = 0;
    virtual qint64 processId() const = 0;
    virtual int exitCode() const = 0;

   signals:
    void log(QStringList lines, MessageLevel level);
    void stateChanged(LaunchProcess::State state);
};

std::unique_ptr<LaunchProcess> createLaunchProcess(QStringDecoder::Encoding outputEncoding,
                                                   QObject* parent = nullptr);
