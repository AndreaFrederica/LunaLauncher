// SPDX-License-Identifier: MPL-2.0

#include "api/LauncherApiCore.h"
#include "api/LauncherApi.h"
#include "api/ApiTypes.h"
#include "api/LauncherApiObjects.h"
#include "api/LauncherApiSupport.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>
#include <optional>

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "LaunchController.h"
#include "cli/UserInteraction.h"
#include "minecraft/auth/AccountData.h"
#include "minecraft/auth/AccountList.h"
#include "minecraft/auth/AuthFlow.h"
#include "minecraft/auth/LocalYggdrasil.h"
#include "minecraft/auth/MinecraftAccount.h"
#include "minecraft/launch/MinecraftTarget.h"
#include "net/RawHeaderProxy.h"
#include "net/Request.h"
#include "settings/SettingsObject.h"
#include "tasks/Task.h"

namespace {
using ApiSchema::stringProperty;
using ApiSchema::boolProperty;
using ApiSchema::objectSchema;

QString accountTypeName(AccountType type)
{
    switch (type) {
        case AccountType::MSA:
            return "microsoft";
        case AccountType::Offline:
            return "offline";
        case AccountType::Yggdrasil:
            return "yggdrasil";
        case AccountType::UnifiedPass:
            return "unified-pass";
    }
    return "unknown";
}

QString accountStateName(AccountState state)
{
    switch (state) {
        case AccountState::Unchecked:
            return "unchecked";
        case AccountState::Offline:
            return "offline";
        case AccountState::Working:
            return "working";
        case AccountState::Online:
            return "online";
        case AccountState::Disabled:
            return "disabled";
        case AccountState::Errored:
            return "errored";
        case AccountState::Expired:
            return "expired";
        case AccountState::Gone:
            return "gone";
    }
    return "unknown";
}

BaseInstance* findInstance(const QString& reference)
{
    auto list = APPLICATION->instances();
    auto instance = list->getInstanceById(reference);
    if (!instance)
        instance = list->getInstanceByManagedName(reference);
    if (!instance) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->at(i)->name().compare(reference, Qt::CaseInsensitive) == 0) {
                instance = list->at(i);
                break;
            }
        }
    }
    return instance;
}

MinecraftAccountPtr findAccount(const QString& reference, int* row = nullptr)
{
    const auto accounts = APPLICATION->accounts();
    for (int i = 0; i < accounts->count(); ++i) {
        const auto account = accounts->at(i);
        if (account->profileId() == reference || account->internalId() == reference ||
            account->profileName().compare(reference, Qt::CaseInsensitive) == 0) {
            if (row)
                *row = i;
            return account;
        }
    }
    return nullptr;
}

QJsonObject listAccounts()
{
    QJsonArray accounts;
    const auto list = APPLICATION->accounts();
    list->refreshCacheStatuses();
    const auto defaultAccount = list->defaultAccount();
    for (int i = 0; i < list->count(); ++i) {
        const auto account = list->at(i);
        const auto object = LauncherApiModel::AccountObject(account.get());
        auto snapshot = object.snapshot(account == defaultAccount);
        snapshot.insert("type", accountTypeName(account->accountType()));
        snapshot.insert("state", accountStateName(account->accountState()));
        accounts.append(snapshot);
    }
    return ApiResult::success(accounts);
}

QJsonObject setDefaultAccount(const QJsonObject& parameters)
{
    const auto reference = parameters.value("account").toString();
    auto accounts = APPLICATION->accounts();
    if (reference.isEmpty() || reference == "-") {
        accounts->setDefaultAccount(nullptr);
        accounts->saveList();
        return ApiResult::success(QJsonObject{ { "default", QJsonValue::Null } });
    }
    const auto account = findAccount(reference);
    if (!account)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Account not found: %1").arg(reference), 2);
    accounts->setDefaultAccount(account);
    accounts->saveList();
    return ApiResult::success(QJsonObject{ { "id", account->profileId() }, { "profileName", account->profileName() }, { "default", true } });
}

QJsonObject removeAccount(const QJsonObject& parameters)
{
    if (!parameters.value("confirm").toBool())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Account removal requires confirm=true."), 2);
    int row = -1;
    const auto reference = parameters.value("account").toString();
    const auto account = findAccount(reference, &row);
    if (!account)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Account not found: %1").arg(reference), 2);
    const auto profileName = account->profileName();
    auto accounts = APPLICATION->accounts();
    accounts->removeAccount(accounts->index(row, 0));
    accounts->saveList();
    return ApiResult::success(QJsonObject{ { "removed", profileName } });
}

QJsonObject configureAccount(const QJsonObject& parameters)
{
    const auto reference = parameters.value("account").toString();
    const auto account = findAccount(reference);
    if (!account)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Account not found: %1").arg(reference), 2);

    auto* data = account->accountData();
    const auto validUrl = [](const QString& value) {
        if (value.isEmpty()) return true;
        const QUrl url(value, QUrl::TolerantMode);
        return url.isValid() && !url.host().isEmpty() && (url.scheme() == "http" || url.scheme() == "https");
    };

    if (data->type == AccountType::Yggdrasil) {
        auto authUrl = data->yggdrasilConfig.authServerUrl;
        auto sessionUrl = data->yggdrasilConfig.sessionServerUrl;
        for (const auto key : { "authUrl", "sessionUrl" }) {
            if (!parameters.contains(key)) continue;
            const auto value = parameters.value(key).toString().trimmed();
            if (!validUrl(value)) return ApiResult::failure(QCoreApplication::translate("OperationService", "%1 must be an HTTP(S) URL.").arg(QString::fromLatin1(key)), 2);
            if (QString::fromLatin1(key) == "authUrl") authUrl = value;
            else sessionUrl = value;
        }
        if (!validUrl(authUrl) || !validUrl(sessionUrl)) return ApiResult::failure(QCoreApplication::translate("OperationService", "Yggdrasil authUrl and sessionUrl must be HTTP(S) URLs."), 2);
        data->yggdrasilConfig.authServerUrl = authUrl;
        data->yggdrasilConfig.sessionServerUrl = sessionUrl;
        if (parameters.contains("sourceName")) data->yggdrasilConfig.sourceName = parameters.value("sourceName").toString().trimmed();
        if (parameters.contains("authenticateEndpoint")) data->yggdrasilConfig.authenticateEndpoint = parameters.value("authenticateEndpoint").toString().trimmed();
        if (parameters.contains("refreshEndpoint")) data->yggdrasilConfig.refreshEndpoint = parameters.value("refreshEndpoint").toString().trimmed();
        if (parameters.contains("validateEndpoint")) data->yggdrasilConfig.validateEndpoint = parameters.value("validateEndpoint").toString().trimmed();
        if (parameters.contains("profileEndpoint")) data->yggdrasilConfig.profileEndpoint = parameters.value("profileEndpoint").toString().trimmed();
        if (parameters.contains("oauthTokenEndpoint")) data->yggdrasilConfig.oauthTokenEndpoint = parameters.value("oauthTokenEndpoint").toString().trimmed();
        if (parameters.contains("tokenType")) {
            const auto tokenType = parameters.value("tokenType").toString();
            if (tokenType.compare("Standard", Qt::CaseInsensitive) != 0 && tokenType.compare("OAuth", Qt::CaseInsensitive) != 0)
                return ApiResult::failure(QCoreApplication::translate("OperationService", "tokenType must be Standard or OAuth."), 2);
            data->yggdrasilConfig.tokenType = tokenType.compare("OAuth", Qt::CaseInsensitive) == 0 ? YggdrasilTokenType::OAuth : YggdrasilTokenType::Standard;
        }
        if (data->yggdrasilConfig.authServerUrl.isEmpty() || data->yggdrasilConfig.sessionServerUrl.isEmpty())
            return ApiResult::failure(QCoreApplication::translate("OperationService", "Yggdrasil accounts require both authUrl and sessionUrl."), 2);
    } else if (data->type == AccountType::UnifiedPass) {
        if (parameters.contains("serverId")) {
            const auto serverId = parameters.value("serverId").toString().trimmed();
            if (serverId.isEmpty()) return ApiResult::failure(QCoreApplication::translate("OperationService", "UnifiedPass serverId cannot be empty."), 2);
            data->unifiedPassConfig.serverId = serverId;
        }
        if (parameters.contains("baseUrl")) {
            const auto baseUrl = parameters.value("baseUrl").toString().trimmed();
            if (!validUrl(baseUrl)) return ApiResult::failure(QCoreApplication::translate("OperationService", "baseUrl must be an HTTP(S) URL."), 2);
            data->unifiedPassConfig.baseUrl = baseUrl;
        }
    } else {
        return ApiResult::failure(QCoreApplication::translate("OperationService", "This account type has no editable authentication configuration."), 2);
    }

    account->changed();
    APPLICATION->accounts()->saveList();
    return ApiResult::success(LauncherApiModel::AccountObject(account.get()).snapshot(APPLICATION->accounts()->defaultAccount() == account));
}

// An account may retain the flow after this synchronous operation returns.
// Scope browser signals to the wait and independently guard its stored selector.
bool waitForAuth(LauncherApi& api, AuthFlow* task, UserInteraction& interaction, QString& error)
{
    QObject callbacks;
    if (task) {
        QObject::connect(task, &AuthFlow::authorizeWithBrowserWithExtra, &callbacks,
                         [&interaction](const QString& url, const QString& code, int expiresIn) { interaction.deviceCode(url, code, expiresIn); });
        QObject::connect(task, &AuthFlow::authorizeWithBrowser, &callbacks,
                         [&interaction](const QUrl& url) { interaction.deviceCode(url.toString(), QString(), 0); });
    }
    return ApiSupport::wait(api, task, interaction, error);
}

bool authenticate(LauncherApi& api, const MinecraftAccountPtr& account, bool deviceCode, const QString& requestedProfile,
                  UserInteraction& interaction, QString& error)
{
    QObject scope;
    const auto selector = [guard = QPointer<QObject>(&scope), &interaction, requestedProfile](const QJsonArray& profiles) -> std::optional<int> {
        if (!guard)
            return std::nullopt;
        if (!requestedProfile.isEmpty()) {
            for (int i = 0; i < profiles.size(); ++i) {
                if (profiles.at(i).toObject().value("id").toString() == requestedProfile)
                    return i;
            }
            return std::nullopt;
        }
        return interaction.select(QObject::tr("Select a game profile"), profiles);
    };
    auto task = account->login(deviceCode, selector);
    return waitForAuth(api, task.get(), interaction, error);
}

QJsonObject refreshAccount(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto reference = parameters.value("account").toString();
    const auto account = findAccount(reference);
    if (!account)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Account not found: %1").arg(reference), 2);
    auto task = account->refresh();
    QString error;
    if (!waitForAuth(api, task.get(), interaction, error))
        return ApiResult::failure(error);
    APPLICATION->accounts()->saveList();
    return ApiResult::success(LauncherApiModel::AccountObject(account.get()).snapshot(APPLICATION->accounts()->defaultAccount() == account));
}

QJsonObject setupMicrosoftProfile(LauncherApi& api, const MinecraftAccountPtr& account, const QString& name, UserInteraction& interaction)
{
    static const QRegularExpression permittedNames("^[a-zA-Z0-9_]{3,16}$");
    if (!permittedNames.match(name).hasMatch())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Minecraft profile names must contain 3-16 letters, digits, or underscores."), 2);

    const auto payload = QJsonDocument(QJsonObject{ { "profileName", name } }).toJson(QJsonDocument::Compact);
    auto [request, response] = Net::Request::makeByteArray(QUrl("https://api.minecraftservices.com/minecraft/profile"), payload);
    request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{
        { "Content-Type", "application/json" },
        { "Accept", "application/json" },
        { "Authorization", QString("Bearer %1").arg(account->accessToken()).toUtf8() },
    }));
    request->setNetwork(APPLICATION->network());
    QString error;
    if (!ApiSupport::wait(api, request.get(), interaction, error)) {
        const auto serverMessage = QJsonDocument::fromJson(*response).object().value("errorMessage").toString();
        return ApiResult::failure(serverMessage.isEmpty() ? error : serverMessage);
    }

    auto refresh = account->refresh();
    if (!ApiSupport::wait(api, refresh.get(), interaction, error))
        return ApiResult::failure(error);
    return ApiResult::success();
}

QJsonObject microsoftProfile(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction, bool create)
{
    const auto account = findAccount(parameters.value("account").toString());
    const auto name = parameters.value("name").toString();
    if (!account || account->accountType() != AccountType::MSA || account->accessToken().isEmpty()) return ApiResult::failure("An authenticated Microsoft account is required.", 2);
    if (!QRegularExpression("^[A-Za-z0-9_]{3,16}$").match(name).hasMatch()) return ApiResult::failure("Invalid Minecraft profile name.", 2);
    if (create) {
        if (account->hasProfile()) return ApiResult::failure("This account already has a Java profile.", 2);
        const auto result = setupMicrosoftProfile(api, account, name, interaction);
        APPLICATION->accounts()->saveList();
        return result;
    }
    auto [request, response] = Net::Request::makeByteArray(QUrl("https://api.minecraftservices.com/minecraft/profile/name/" + name + "/available"));
    request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{ { "Authorization", "Bearer " + account->accessToken().toUtf8() } }));
    request->setNetwork(APPLICATION->network());
    QString error;
    if (!ApiSupport::wait(api, request.get(), interaction, error)) return ApiResult::failure(error);
    const auto status = QJsonDocument::fromJson(*response).object().value("status").toString();
    if (status.isEmpty()) return ApiResult::failure("Invalid profile availability response.");
    return ApiResult::success(QJsonObject{ { "name", name }, { "status", status }, { "available", status == "AVAILABLE" } });
}

QJsonObject loginAccount(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    auto type = parameters.value("type").toString().trimmed().toLower();
    if (type == "msa" || type == "microsoft-account") type = "microsoft";
    auto* accounts = APPLICATION->accounts();
    if ((type == "yggdrasil" || type == "unified-pass") && !accounts->canAddThirdPartyAccount())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Third-party account creation is unavailable in this developer configuration."), 2);
    auto username = parameters.value("username").toString();
    const bool restrictedOffline = type == "offline" && !accounts->restrictedOfflineName().isEmpty();
    if (username.isEmpty() && type != "microsoft" && !restrictedOffline) {
        const auto value = interaction.input(QCoreApplication::translate("OperationService", "Username"), false);
        if (!value || value->trimmed().isEmpty())
            return ApiResult::failure(QCoreApplication::translate("OperationService", "A username is required."), 2);
        username = value->trimmed();
    }

    MinecraftAccountPtr account;
    if (type == "offline") {
        QString error;
        const auto uuidMode = parameters.value("offlineUuidMode").toString("default").trimmed().toLower();
        account = accounts->createOfflineAccount(username, uuidMode, parameters.value("offlineUuid").toString(), error);
        if (!account)
            return ApiResult::failure(error, 2);
    } else if (type == "microsoft") {
        account = MinecraftAccount::createBlankMSA();
    } else if (type == "yggdrasil" || type == "unified-pass") {
        const auto password = parameters.contains("password") ? std::optional<QString>(parameters.value("password").toString()) : interaction.input(QCoreApplication::translate("OperationService", "Password"), true);
        if (!password)
            return ApiResult::failure(QCoreApplication::translate("OperationService", "A password is required; use an interactive terminal or --password-stdin."), 2);
        if (type == "yggdrasil") {
            const auto authUrl = parameters.value("authUrl").toString();
            const auto sessionUrl = parameters.value("sessionUrl").toString();
            const auto managedLocal = parameters.value("managedLocal").toBool(false);
            if (!managedLocal && (authUrl.isEmpty() || sessionUrl.isEmpty()))
                return ApiResult::failure(QCoreApplication::translate("OperationService", "Yggdrasil login requires authUrl and sessionUrl."), 2);
            const auto isHttpUrl = [](const QString& value) {
                const QUrl url(value, QUrl::TolerantMode);
                return url.isValid() && !url.host().isEmpty() && (url.scheme() == "http" || url.scheme() == "https");
            };
            if (!managedLocal && (!isHttpUrl(authUrl) || !isHttpUrl(sessionUrl)))
                return ApiResult::failure(QCoreApplication::translate("OperationService", "Yggdrasil authUrl and sessionUrl must be HTTP(S) URLs."), 2);
            account =
                MinecraftAccount::createYggdrasil(username, *password, authUrl, sessionUrl, parameters.value("sourceName").toString(),
                    parameters.value("refreshEndpoint").toString(), parameters.value("validateEndpoint").toString(),
                    parameters.value("authenticateEndpoint").toString(), parameters.value("profileEndpoint").toString(),
                    parameters.value("oauthTokenEndpoint").toString(), parameters.value("tokenType").toString().compare("OAuth", Qt::CaseInsensitive) == 0 ? YggdrasilTokenType::OAuth : YggdrasilTokenType::Standard);
            account->accountData()->yggdrasilConfig.managedLocal = managedLocal;
            if (managedLocal) {
                QJsonObject profile;
                QString localError;
                if (!LocalYggdrasil::instance().ensureProfile(username, *password, profile, localError))
                    return ApiResult::failure(localError.isEmpty() ? QCoreApplication::translate("OperationService", "Could not provision the local verification account.") : localError, 2);
                // Keep the launcher account bound to the profile created in the
                // local service even if the first authentication attempt is
                // interrupted. This also lets skin management repair older
                // accounts by name.
                account->accountData()->minecraftProfile.id = profile.value("id").toString();
                account->accountData()->minecraftProfile.name = profile.value("name").toString(username);
            }
        } else {
            const auto serverId = parameters.value("serverId").toString();
            if (serverId.isEmpty())
                return ApiResult::failure(QCoreApplication::translate("OperationService", "UnifiedPass login requires serverId."), 2);
            const auto baseUrl = parameters.value("baseUrl").toString().trimmed();
            if (!baseUrl.isEmpty()) {
                const QUrl url(baseUrl, QUrl::TolerantMode);
                if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https"))
                    return ApiResult::failure(QCoreApplication::translate("OperationService", "UnifiedPass baseUrl must be an HTTP(S) URL."), 2);
            }
            account = MinecraftAccount::createUnifiedPass(username, *password, serverId, baseUrl);
        }
    } else {
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unsupported account type: %1").arg(type), 2);
    }

    if (type != "offline") {
        QString error;
        if (!authenticate(api, account, type == "microsoft", parameters.value("profileId").toString(), interaction, error))
            return ApiResult::failure(error);
        if (type == "microsoft" && !account->hasProfile()) {
            auto profileName = parameters.value("minecraftProfileName").toString();
            if (profileName.isEmpty()) {
                const auto value = interaction.input(QCoreApplication::translate("OperationService", "New Minecraft Java profile name"), false);
                if (value)
                    profileName = value->trimmed();
            }
            if (profileName.isEmpty())
                return ApiResult::failure(QCoreApplication::translate("OperationService", "This Microsoft account has no Java profile. Provide minecraftProfileName to create one."), 2);
            const auto setupResult = setupMicrosoftProfile(api, account, profileName, interaction);
            if (!setupResult.value("ok").toBool())
                return setupResult;
        }
    }

    accounts->addAccount(account);
    if (!accounts->defaultAccount())
        accounts->setDefaultAccount(account);
    accounts->saveList();
    return ApiResult::success(LauncherApiModel::AccountObject(account.get()).snapshot(accounts->defaultAccount() == account));
}

QJsonObject launchInstance(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto instanceId = parameters.value("instance").toString();
    auto instance = findInstance(instanceId);
    if (!instance)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Instance not found: %1").arg(instanceId), 2);

    MinecraftAccountPtr account;
    const auto modeName = parameters.value("mode").toString("normal");
    if (!QStringList{ "normal", "offline", "demo" }.contains(modeName)) return ApiResult::failure("mode must be normal, offline, or demo.", 2);
    const auto profile = parameters.value("profile").toString();
    const auto accountId = parameters.value("account").toString();
    if (!accountId.isEmpty() || !profile.isEmpty()) {
        account = findAccount(accountId.isEmpty() ? profile : accountId);
        if (!account) return ApiResult::failure("Selected account not found.", 2);
    } else {
        if (instance->settings()->get("UseAccountForInstance").toBool()) account = findAccount(instance->settings()->get("InstanceAccountId").toString());
        if (!account)
            account = APPLICATION->accounts()->defaultAccount();
    }

    const auto offlineName = parameters.value("offlineName").toString();
    auto mode = modeName == "demo" ? LaunchMode::Demo : modeName == "offline" ? LaunchMode::Offline : LaunchMode::Normal;
    if (!offlineName.isEmpty()) {
        if (!QRegularExpression("^[A-Za-z0-9_]{1,16}$").match(offlineName).hasMatch()) return ApiResult::failure("Invalid offline player name.", 2);
        if (mode != LaunchMode::Demo) { mode = LaunchMode::Offline; account = MinecraftAccount::createOffline(offlineName); }
    }
    if (!account && mode != LaunchMode::Demo && offlineName.isEmpty()) {
        QJsonArray choices;
        auto accounts = APPLICATION->accounts();
        for (int i = 0; i < accounts->count(); ++i) choices.append(QJsonObject{ { "id", accounts->at(i)->internalId() }, { "name", accounts->at(i)->profileName() } });
        if (!choices.isEmpty()) {
            const auto selected = interaction.select("Choose the account to launch", choices);
            if (!selected) return ApiResult::failure("Account selection cancelled.", 2);
            if (*selected >= 0 && *selected < accounts->count()) account = accounts->at(*selected);
        }
    }
    if (!account && mode != LaunchMode::Demo)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "No account is available. Log in or pass an offline player name."), 2);
    if (account && account->accountType() == AccountType::MSA && !account->hasProfile() && mode == LaunchMode::Normal) {
        auto name = parameters.value("minecraftProfileName").toString();
        if (name.isEmpty()) {
            const auto input = interaction.input("Choose your Minecraft Java profile name", false);
            if (!input) return ApiResult::failure("Profile creation cancelled.", 2);
            name = *input;
        }
        const auto result = setupMicrosoftProfile(api, account, name, interaction);
        if (!result.value("ok").toBool()) return result;
        APPLICATION->accounts()->saveList();
    }

    MinecraftTarget::Ptr target;
    if (!parameters.value("server").toString().isEmpty())
        target.reset(new MinecraftTarget(MinecraftTarget::parse(parameters.value("server").toString(), false)));
    else if (!parameters.value("world").toString().isEmpty())
        target.reset(new MinecraftTarget(MinecraftTarget::parse(parameters.value("world").toString(), true)));

    const auto launchedId = instance->id();
    auto controller = new LaunchController();
    const auto profilerName = parameters.value("profiler").toString();
    if (!profilerName.isEmpty()) {
        const auto profiler = APPLICATION->profilers().value(profilerName);
        if (!profiler) { delete controller; return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown profiler."), 2); }
        controller->setProfiler(profiler.get());
    }
    controller->setParent(&api);
    controller->setHeadless(true);
    controller->setInstance(instance);
    controller->setLaunchMode(mode);
    controller->setOfflineName(offlineName);
    controller->setAccountToUse(account);
    controller->setTargetToJoin(target);
    const auto requestedProfile = parameters.value("profileId").toString();
    const auto requestedUsername = parameters.value("username").toString();
    controller->setReauthenticateHandler([&api, &interaction, requestedProfile, requestedUsername](
                                             const MinecraftAccountPtr& expired, const QString& reason) -> MinecraftAccountPtr {
        interaction.status(reason);
        MinecraftAccountPtr replacement = expired;
        if (expired->accountType() != AccountType::MSA) {
            auto username = requestedUsername;
            if (username.isEmpty()) {
                const auto input = interaction.input(QCoreApplication::translate("OperationService", "Username"), false);
                if (!input)
                    return nullptr;
                username = input->trimmed();
            }
            const auto password = interaction.input(QCoreApplication::translate("OperationService", "Password"), true);
            if (!password)
                return nullptr;
            const auto data = expired->accountData();
            if (expired->accountType() == AccountType::Yggdrasil) {
                const auto& config = data->yggdrasilConfig;
                replacement =
                    MinecraftAccount::createYggdrasil(username, *password, config.authServerUrl, config.sessionServerUrl, config.sourceName,
                                                      config.refreshEndpoint, config.validateEndpoint, config.authenticateEndpoint,
                                                      config.profileEndpoint, config.oauthTokenEndpoint, config.tokenType);
                replacement->accountData()->yggdrasilConfig.managedLocal = config.managedLocal;
            } else {
                const auto& config = data->unifiedPassConfig;
                replacement = MinecraftAccount::createUnifiedPass(username, *password, config.serverId, config.baseUrl);
            }
        }

        QString error;
        if (!authenticate(api, replacement, replacement->accountType() == AccountType::MSA, requestedProfile, interaction, error)) {
            interaction.status(error);
            return nullptr;
        }

        auto accounts = APPLICATION->accounts();
        if (!accounts->replaceAuthenticatedAccount(expired, replacement)) {
            interaction.status(QCoreApplication::translate("OperationService", "Please sign in with the original account."));
            return nullptr;
        }
        accounts->saveList();
        return replacement;
    });

    bool started = false;
    qint64 pid = -1;
    QEventLoop loop;
    QObject::connect(controller, &LaunchController::gameStarted, &loop, [&](qint64 processId) {
        started = true;
        pid = processId;
        if (!parameters.value("wait").toBool())
            loop.quit();
    });
    QObject::connect(controller, &Task::status, &loop, [&interaction](const QString& status) { interaction.status(status); });
    QObject::connect(controller, &LaunchController::logLine, &loop, [&interaction](const QString& line) { interaction.status(line); });
    QObject::connect(controller, &Task::finished, &loop, &QEventLoop::quit);
    api.trackTask(controller);
    controller->start();
    if (!controller->isFinished() && (!started || parameters.value("wait").toBool()))
        loop.exec();

    const bool wait = parameters.value("wait").toBool();
    // A detached launch must not retain the caller or its credentials.
    controller->setReauthenticateHandler({});
    api.clearTrackedTask(controller);
    if (!wait && started) {
        controller->deleteLater();
        return ApiResult::success(QJsonObject{ { "instance", launchedId }, { "pid", pid }, { "detached", true } });
    }
    const bool ok = controller->wasSuccessful();
    const auto error = controller->failReason();
    controller->deleteLater();
    if (!ok)
        return ApiResult::failure(error.isEmpty() ? QCoreApplication::translate("OperationService", "Launch failed.") : error);
    return ApiResult::success(QJsonObject{ { "instance", launchedId }, { "pid", pid }, { "detached", false } });
}

}  // namespace

void registerLauncherApiAccounts(LauncherApi& api)
{
    const auto instance = stringProperty("Instance ID, managed name, or display name.");
    const auto account = stringProperty("Account ID or profile name.");

    api.registerOperation({ "account.list", "List launcher accounts.",
                            objectSchema({}) },
                          [](const QJsonObject&, UserInteraction&) {
                              return listAccounts();
                          });

    api.registerOperation({ "account.profile.check-name", "Check a Minecraft Java profile name before creation.",
                            objectSchema({ { "account", account },
                                           { "name", stringProperty("Minecraft profile name.") } },
                                         { "account", "name" }), "accounts" },
                          [&api](const QJsonObject& parameters, UserInteraction& interaction) {
                              return microsoftProfile(api, parameters, interaction, false);
                          });

    api.registerOperation({ "account.profile.create", "Create a missing Java profile for an authenticated Microsoft account.",
                            objectSchema({ { "account", account },
                                           { "name", stringProperty("Minecraft profile name.") } },
                                         { "account", "name" }), "accounts", true },
                          [&api](const QJsonObject& parameters, UserInteraction& interaction) {
                              return microsoftProfile(api, parameters, interaction, true);
                          });

    api.registerOperation({ "account.login", "Add a launcher account.",
                            objectSchema({ { "type", stringProperty("microsoft, offline, yggdrasil, or unified-pass.") },
                                           { "username", stringProperty("username") },
                                           { "password", stringProperty("password") },
                                           { "authUrl", stringProperty("Yggdrasil auth URL.") },
                                           { "sessionUrl", stringProperty("Yggdrasil session URL.") },
                                           { "profileId", stringProperty("profileId") },
                                           { "sourceName", stringProperty("sourceName") },
                                           { "serverId", stringProperty("serverId") },
                                           { "baseUrl", stringProperty("baseUrl") },
                                           { "minecraftProfileName", stringProperty("minecraftProfileName") },
                                           { "refreshEndpoint", stringProperty("refreshEndpoint") },
                                           { "validateEndpoint", stringProperty("validateEndpoint") },
                                           { "authenticateEndpoint", stringProperty("authenticateEndpoint") },
                                           { "profileEndpoint", stringProperty("profileEndpoint") },
                                           { "oauthTokenEndpoint", stringProperty("oauthTokenEndpoint") },
                                           { "tokenType", stringProperty("tokenType") },
                                           { "managedLocal", boolProperty("Use the launcher-managed local verification service.") },
                                           { "offlineUuidMode", stringProperty("Offline UUID mode: default, random, or custom.") },
                                           { "offlineUuid", stringProperty("Custom offline UUID when offlineUuidMode=custom.") } },
                                         { "type" }) },
                          [&api](const QJsonObject& parameters, UserInteraction& interaction) {
                              return loginAccount(api, parameters, interaction);
                          });

    api.registerOperation({ "account.configure", "Update non-secret configuration for an existing account.",
                            objectSchema({ { "account", account },
                                           { "authUrl", stringProperty("Yggdrasil authentication URL.") },
                                           { "sessionUrl", stringProperty("Yggdrasil session URL.") },
                                           { "sourceName", stringProperty("Yggdrasil provider name.") },
                                           { "authenticateEndpoint", stringProperty("Yggdrasil authenticate endpoint.") },
                                           { "refreshEndpoint", stringProperty("Yggdrasil refresh endpoint.") },
                                           { "validateEndpoint", stringProperty("Yggdrasil validate endpoint.") },
                                           { "profileEndpoint", stringProperty("Yggdrasil profile endpoint.") },
                                           { "oauthTokenEndpoint", stringProperty("Yggdrasil OAuth token endpoint.") },
                                           { "tokenType", stringProperty("Standard or OAuth.") },
                                           { "serverId", stringProperty("UnifiedPass server ID.") },
                                           { "baseUrl", stringProperty("UnifiedPass API base URL.") } },
                                         { "account" }) },
                          [](const QJsonObject& parameters, UserInteraction&) {
                              return configureAccount(parameters);
                          });

    api.registerOperation({ "account.set-default", "Set or clear the default account.",
                            objectSchema({ { "account", account } },
                                         { "account" }) },
                          [](const QJsonObject& parameters, UserInteraction&) {
                              return setDefaultAccount(parameters);
                          });

    api.registerOperation({ "account.refresh", "Refresh an account.",
                            objectSchema({ { "account", account } },
                                         { "account" }) },
                          [&api](const QJsonObject& parameters, UserInteraction& interaction) {
                              return refreshAccount(api, parameters, interaction);
                          });

    api.registerOperation({ "account.remove", "Remove an account.",
                            objectSchema({ { "account", account },
                                           { "confirm", boolProperty("Confirm removal.") } },
                                         { "account", "confirm" }), {}, true },
                          [](const QJsonObject& parameters, UserInteraction&) {
                              return removeAccount(parameters);
                          });

    api.registerOperation({ "instance.launch", "Launch an instance.",
                            objectSchema({ { "instance", instance },
                                           { "profile", stringProperty("Account profile.") },
                                           { "offlineName", stringProperty("Offline player name.") },
                                           { "server", stringProperty("Server to join.") },
                                           { "world", stringProperty("World to join.") },
                                           { "wait", boolProperty("Wait for exit.") },
                                           { "profileId", stringProperty("profileId") },
                                           { "username", stringProperty("username") },
                                           { "password", stringProperty("password") },
                                           { "profiler", stringProperty("Optional profiler ID, such as jprofiler or jvisualvm.") },
                                           { "account", stringProperty("Account internal or profile ID; otherwise use instance/default account or prompt.") },
                                           { "mode", stringProperty("normal (default), offline, or demo.") },
                                           { "minecraftProfileName", stringProperty("Profile name to create for a Microsoft account without a Java profile.") } },
                                         { "instance" }) },
                          [&api](const QJsonObject& parameters, UserInteraction& interaction) {
                              return launchInstance(api, parameters, interaction);
                          });
}
