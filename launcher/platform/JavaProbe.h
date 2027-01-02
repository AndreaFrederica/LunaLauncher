#pragma once

#include <QByteArray>
#include <QProcessEnvironment>
#include <QObject>
#include <QStringList>

#include <memory>

/** Platform-neutral transport for the Java compatibility probe. */
class JavaProbe : public QObject {
    Q_OBJECT

   public:
    explicit JavaProbe(QObject* parent = nullptr) : QObject(parent) {}
    ~JavaProbe() override = default;

    virtual void start(const QString& program,
                       const QStringList& arguments,
                       const QProcessEnvironment& environment) = 0;
    virtual void kill() = 0;

   signals:
    void output(QByteArray data, bool standardError);
    void finished(int exitCode, bool crashed);
    void failed(QString reason);
};

std::unique_ptr<JavaProbe> createJavaProbe(QObject* parent = nullptr);
