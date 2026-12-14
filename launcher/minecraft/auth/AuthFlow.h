#pragma once

#include <QImage>
#include <QList>
#include <QObject>
#include <QSet>
#include <QUuid>

#include <functional>
#include <optional>

#include "minecraft/auth/AccountData.h"
#include "minecraft/auth/AuthStep.h"
#include "tasks/Task.h"

class AuthFlow : public Task {
    Q_OBJECT

   public:
    enum class Action { Refresh, Login, DeviceCode, LittleSkinOAuth };

    using ProfileSelector = std::function<std::optional<int>(const QJsonArray&)>;

    explicit AuthFlow(AccountData* data, Action action = Action::Refresh, ProfileSelector selector = {});
    virtual ~AuthFlow() = default;

    void executeTask() override;
    bool canAbort() const override { return true; }
    TaskStepProgressList getStepProgress() const override;

    AccountTaskState taskState() { return m_taskState; }

   public slots:
    bool abort() override;

   signals:
    void authorizeWithBrowser(const QUrl& url);
    void authorizeWithBrowserWithExtra(QString url, QString code, int expiresIn);

   protected:
    void succeed();
    void nextStep();

   private slots:
    // NOTE: true -> non-terminal state, false -> terminal state
    bool changeState(AccountTaskState newState, QString reason = QString());
    void stepFinished(AccountTaskState resultingState, QString message);

   private:
    struct FinishedStep {
        QUuid id;
        QString label;
    };

    AccountTaskState m_taskState = AccountTaskState::STATE_CREATED;
    QList<AuthStep::Ptr> m_steps;
    AuthStep::Ptr m_currentStep;
    AccountData* m_data = nullptr;
    QList<FinishedStep> m_finishedSteps;
    QString m_failedStep;
    QUuid m_failedStepId;
};
