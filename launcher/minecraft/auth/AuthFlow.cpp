#include <QDebug>
#include <QNetworkReply>
#include <QNetworkRequest>
#include "minecraft/auth/YggdrasilAddress.h"

#include "minecraft/auth/AccountData.h"
#include "minecraft/auth/LocalYggdrasil.h"
#include "minecraft/auth/steps/EntitlementsStep.h"
#include "minecraft/auth/steps/GetSkinStep.h"
#include "minecraft/auth/steps/LauncherLoginStep.h"
#include "minecraft/auth/steps/LittleSkinMinecraftTokenStep.h"
#include "minecraft/auth/steps/LittleSkinOAuthStep.h"
#include "minecraft/auth/steps/MSADeviceCodeStep.h"
#include "minecraft/auth/steps/MSAStep.h"
#include "minecraft/auth/steps/MinecraftProfileStep.h"
#include "minecraft/auth/steps/UnifiedPassAuthStep.h"
#include "minecraft/auth/steps/UnifiedPassMetaStep.h"
#include "minecraft/auth/steps/XboxAuthorizationStep.h"
#include "minecraft/auth/steps/XboxUserStep.h"
#include "minecraft/auth/steps/YggdrasilAuthStep.h"
#include "minecraft/auth/steps/YggdrasilProfileSelectStep.h"
#include "minecraft/auth/steps/YggdrasilProfileStep.h"
#include "tasks/Task.h"

#include "AuthFlow.h"

#include <Application.h>

AuthFlow::AuthFlow(AccountData* data, Action action, ProfileSelector selector) : Task(), m_data(data)
{
    if (data->type == AccountType::MSA) {
        if (action == Action::DeviceCode) {
            auto oauthStep = makeShared<MSADeviceCodeStep>(m_data);
            connect(oauthStep.get(), &MSADeviceCodeStep::authorizeWithBrowser, this, &AuthFlow::authorizeWithBrowserWithExtra);
            m_steps.append(oauthStep);
        } else {
            auto oauthStep = makeShared<MSAStep>(m_data, action == Action::Refresh);
            connect(oauthStep.get(), &MSAStep::authorizeWithBrowser, this, &AuthFlow::authorizeWithBrowser);
            m_steps.append(oauthStep);
        }
        m_steps.append(makeShared<XboxUserStep>(m_data));
        m_steps.append(
            makeShared<XboxAuthorizationStep>(m_data, &m_data->mojangservicesToken, "rp://api.minecraftservices.com/", "Mojang"));
        m_steps.append(makeShared<LauncherLoginStep>(m_data));
        m_steps.append(makeShared<EntitlementsStep>(m_data));
        m_steps.append(makeShared<MinecraftProfileStep>(m_data));
        m_steps.append(makeShared<GetSkinStep>(m_data));
    } else if (data->type == AccountType::Yggdrasil) {
        // LittleSkin Connect uses OAuth for profile discovery, then exchanges the
        // selected profile for a standard Yggdrasil Minecraft access token.
        if (action == Action::LittleSkinOAuth || (action != Action::Refresh && m_data->yggdrasilConfig.littleSkinConnect)) {
            auto oauth = makeShared<LittleSkinOAuthStep>(m_data);
            connect(oauth.get(), &LittleSkinOAuthStep::authorizeWithBrowser, this, &AuthFlow::authorizeWithBrowserWithExtra);
            m_steps.append(oauth);
            auto selectorStep = makeShared<YggdrasilProfileSelectStep>(m_data);
            selectorStep->setSelector(selector);
            m_steps.append(selectorStep);
            m_steps.append(makeShared<LittleSkinMinecraftTokenStep>(m_data));
            m_steps.append(makeShared<YggdrasilProfileStep>(m_data));
            m_steps.append(makeShared<GetSkinStep>(m_data));
        } else {
            // The official preset already specifies the complete API root. Bare
            // domains and custom servers still need ALI discovery.
            const auto& config = data->yggdrasilConfig;
            const QUrl littleSkinRoot(QStringLiteral("https://littleskin.cn/api/yggdrasil"));
            const bool littleSkinPreset = QUrl(config.authServerUrl).matches(littleSkinRoot, QUrl::StripTrailingSlash) &&
                                          QUrl(config.sessionServerUrl).matches(littleSkinRoot, QUrl::StripTrailingSlash);
            if (!config.managedLocal && !config.littleSkinConnect && !littleSkinPreset && action != Action::Refresh)
                m_steps.append(makeShared<YggdrasilAddress::Discover>(m_data));
            // Yggdrasil authentication flow
            if (action == Action::Refresh) {
                m_steps.append(makeShared<YggdrasilAuthStep>(m_data, YggdrasilAuthStep::RequestType::Refresh));
            } else {
                m_steps.append(makeShared<YggdrasilAuthStep>(m_data, YggdrasilAuthStep::RequestType::Authenticate));
            }
            // Profile selection step - it will auto-select if only one profile, show dialog if multiple
            auto profileSelectStep = makeShared<YggdrasilProfileSelectStep>(m_data);
            profileSelectStep->setSelector(selector);
            m_steps.append(profileSelectStep);
            m_steps.append(makeShared<YggdrasilProfileStep>(m_data));
            m_steps.append(makeShared<GetSkinStep>(m_data));
        }
    } else if (data->type == AccountType::UnifiedPass) {
        m_steps.append(makeShared<UnifiedPassMetaStep>(m_data));
        const auto request = action == Action::Refresh ? UnifiedPassAuthStep::RequestType::Validate
                                                       : UnifiedPassAuthStep::RequestType::Authenticate;
        m_steps.append(makeShared<UnifiedPassAuthStep>(m_data, request));
        auto profileSelectStep = makeShared<YggdrasilProfileSelectStep>(m_data);
        profileSelectStep->setSelector(selector);
        m_steps.append(profileSelectStep);
        m_steps.append(makeShared<YggdrasilProfileStep>(m_data));
        m_steps.append(makeShared<GetSkinStep>(m_data));
    }
    // Offline accounts don't need any steps
    changeState(AccountTaskState::STATE_CREATED);
}

void AuthFlow::succeed()
{
    if ((m_data->type == AccountType::MSA || m_data->type == AccountType::Yggdrasil) &&
        m_data->minecraftProfile.validity == Validity::Certain &&
        (m_data->type == AccountType::Yggdrasil || m_data->minecraftEntitlement.validity == Validity::Certain)) {
        if (m_data->type == AccountType::MSA)
            m_data->officialVerifiedAt = QDateTime::currentDateTimeUtc();
        LocalYggdrasil::instance().saveAccountSnapshot(*m_data);
    }
    if (m_data->type == AccountType::UnifiedPass)
        m_data->unifiedPassConfig.verifiedAt = QDateTime::currentDateTimeUtc();
    m_data->validity_ = Validity::Certain;
    changeState(AccountTaskState::STATE_SUCCEEDED, tr("Finished all authentication steps"));
}

void AuthFlow::executeTask()
{
    if (m_data->type == AccountType::Yggdrasil && m_data->yggdrasilConfig.managedLocal) {
        QString error;
        auto& service = LocalYggdrasil::instance();
        if (!service.ensureRunning(error)) {
            changeState(AccountTaskState::STATE_FAILED_SOFT, error);
            return;
        }
        m_data->yggdrasilConfig.authServerUrl = service.apiUrl();
        m_data->yggdrasilConfig.sessionServerUrl = service.apiUrl();
        // Managed accounts always use the bundled service's API contract.
        // Normalize existing accounts too: older entries omitted these paths
        // and fell back to /sessionserver/refresh, which the service rejects.
        m_data->yggdrasilConfig.authenticateEndpoint = "/authserver/authenticate";
        m_data->yggdrasilConfig.refreshEndpoint = "/authserver/refresh";
        m_data->yggdrasilConfig.validateEndpoint = "/authserver/validate";
        m_data->yggdrasilConfig.profileEndpoint = "/sessionserver/session/minecraft/profile/{uuid}";
        m_data->yggdrasilConfig.tokenType = YggdrasilTokenType::Standard;
    }
    changeState(AccountTaskState::STATE_WORKING, tr("Initializing"));
    nextStep();
}

TaskStepProgressList AuthFlow::getStepProgress() const
{
    TaskStepProgressList result;
    auto add = [&result](const QUuid& id, const QString& label, TaskStepState state) {
        if (label.isEmpty())
            return;
        auto step = std::make_shared<TaskStepProgress>(id);
        step->label = label;
        step->state = state;
        step->current = state == TaskStepState::Succeeded ? 1 : 0;
        step->total = 1;
        result.append(step);
    };
    for (const auto& step : m_finishedSteps)
        add(step.id, step.label, TaskStepState::Succeeded);
    if (!m_failedStep.isEmpty())
        add(m_failedStepId, m_failedStep, TaskStepState::Failed);
    if (m_currentStep)
        add(m_currentStep->progressId(), m_currentStep->describe(), TaskStepState::Running);
    for (const auto& step : m_steps)
        add(step->progressId(), step->describe(), TaskStepState::Waiting);
    return result;
}

void AuthFlow::nextStep()
{
    if (!Task::isRunning()) {
        return;
    }
    if (m_steps.size() == 0) {
        // we got to the end without an incident... assume this is all.
        m_currentStep.reset();
        succeed();
        return;
    }
    m_currentStep = m_steps.front();
    qDebug() << "AuthFlow:" << m_currentStep->describe();
    setStatus(m_currentStep->describe());
    m_steps.pop_front();
    connect(m_currentStep.get(), &AuthStep::finished, this, &AuthFlow::stepFinished);

    m_currentStep->perform();
}

void AuthFlow::stepFinished(AccountTaskState resultingState, QString message)
{
    if (!isRunning() || !m_currentStep || sender() != m_currentStep.get())
        return;
    // A provider can emit multiple error signals for a single response.
    disconnect(m_currentStep.get(), &AuthStep::finished, this, &AuthFlow::stepFinished);
    if (resultingState == AccountTaskState::STATE_WORKING || resultingState == AccountTaskState::STATE_SUCCEEDED) {
        m_finishedSteps.append(FinishedStep{ m_currentStep->progressId(), m_currentStep->describe() });
    } else {
        m_failedStep = m_currentStep->describe();
        m_failedStepId = m_currentStep->progressId();
    }
    if (resultingState == AccountTaskState::STATE_OFFLINE)
        message = m_currentStep->networkError().description() + QStringLiteral(" ") + message;
    if (changeState(resultingState, message))
        nextStep();
}

bool AuthFlow::changeState(AccountTaskState newState, QString reason)
{
    m_taskState = newState;
    setDetails(reason);
    if (isFinished())
        return false;
    switch (newState) {
        case AccountTaskState::STATE_CREATED: {
            setStatus(tr("Waiting..."));
            m_data->errorString.clear();
            m_data->offlineReason = {};
            return true;
        }
        case AccountTaskState::STATE_WORKING: {
            if (!m_currentStep) {
                setStatus(tr("Preparing to log in..."));
            }
            m_data->accountState = AccountState::Working;
            return true;
        }
        case AccountTaskState::STATE_SUCCEEDED: {
            setStatus(tr("Authentication task succeeded."));
            m_data->accountState = AccountState::Online;
            emitSucceeded();
            return false;
        }
        case AccountTaskState::STATE_OFFLINE: {
            LocalYggdrasil::instance().restoreAccountSnapshot(*m_data);
            if (!isRunning())
                return false;
            m_data->offlineReason = m_currentStep->networkError();
            setStatus(m_data->offlineReason.description());
            m_data->errorString = reason;
            m_data->accountState = AccountState::Offline;
            emitFailed(reason);
            return false;
        }
        case AccountTaskState::STATE_DISABLED: {
            setStatus(tr("Client ID has changed. New session needs to be created."));
            m_data->errorString = reason;
            m_data->accountState = AccountState::Disabled;
            emitFailed(reason);
            return false;
        }
        case AccountTaskState::STATE_FAILED_SOFT: {
            setStatus(tr("Encountered an error during authentication."));
            m_data->errorString = reason;
            m_data->accountState = AccountState::Errored;
            emitFailed(reason);
            return false;
        }
        case AccountTaskState::STATE_FAILED_HARD: {
            if (m_data->type == AccountType::MSA)
                LocalYggdrasil::instance().removeAccountSnapshot(m_data->profileId());
            setStatus(tr("Failed to authenticate. The session has expired."));
            m_data->errorString = reason;
            m_data->accountState = AccountState::Expired;
            emitFailed(reason);
            return false;
        }
        case AccountTaskState::STATE_FAILED_GONE: {
            if (m_data->type == AccountType::MSA)
                LocalYggdrasil::instance().removeAccountSnapshot(m_data->profileId());
            setStatus(tr("Failed to authenticate. The account no longer exists."));
            m_data->errorString = reason;
            m_data->accountState = AccountState::Gone;
            emitFailed(reason);
            return false;
        }
        default: {
            setStatus(tr("..."));
            QString error = tr("Unknown account task state: %1").arg(int(newState));
            m_data->accountState = AccountState::Errored;
            emitFailed(error);
            return false;
        }
    }
}
bool AuthFlow::abort()
{
    if (!isRunning())
        return false;
    if (m_currentStep) {
        // A step may synchronously signal failure from abort(). Cancellation
        // must not be turned into a credential rejection or an offline login.
        disconnect(m_currentStep.get(), &AuthStep::finished, this, &AuthFlow::stepFinished);
        m_currentStep->abort();
    }
    // MinecraftAccount::authFailed resets a cancelled refresh to Unchecked.
    m_taskState = AccountTaskState::STATE_WORKING;
    emitAborted();
    return true;
}
