// SPDX-License-Identifier: MPL-2.0

#include <QScopeGuard>
#include "api/ApiTypes.h"
#include "api/LauncherApi.h"
#include "api/LauncherApiCore.h"
#include "api/LauncherApiObjects.h"
#include "api/LauncherApiSupport.h"
#include "api/LittleSkinApi.h"
#include "minecraft/auth/YggdrasilAddress.h"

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
using ApiSchema::boolProperty;
using ApiSchema::objectSchema;
using ApiSchema::stringProperty;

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
    return LauncherApiModel::InstanceObject::resolve(reference).get();
}

MinecraftAccountPtr findAccount(const QString& reference, int* row = nullptr)
{
    return APPLICATION->accounts()->resolveAccount(reference, row);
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
    return ApiResult::success(
        QJsonObject{ { "id", account->profileId() }, { "profileName", account->profileName() }, { "default", true } });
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

    if (account->currentTask())
        return ApiResult::failure("Account is busy.", 2);
    auto updated = *account->accountData();
    auto* data = &updated;
    const auto original = *data;
    if (data->yggdrasilConfig.littleSkinConnect)
        return ApiResult::failure("LittleSkin Connect uses fixed service endpoints.", 2);
    if (data->type == AccountType::Yggdrasil) {
        const auto& current = original.yggdrasilConfig;
        auto authUrl = parameters.value("authUrl").toString(current.authServerUrl);
        auto sessionUrl = parameters.value("sessionUrl").toString(current.sessionServerUrl == current.authServerUrl ? QString() : current.sessionServerUrl);
        if (!YggdrasilAddress::normalize(authUrl, sessionUrl))
            return ApiResult::failure(QObject::tr("Enter a valid Yggdrasil API address."), 2);
        if (parameters.contains("tokenType") && !QStringList{"standard", "oauth"}.contains(parameters.value("tokenType").toString().toLower()))
            return ApiResult::failure("Invalid token type.", 2);
        data->yggdrasilConfig.authServerUrl = authUrl;
        data->yggdrasilConfig.sessionServerUrl = sessionUrl;
        if (parameters.contains("sourceName"))
            data->yggdrasilConfig.sourceName = parameters.value("sourceName").toString().trimmed();
        if (parameters.contains("authenticateEndpoint"))
            data->yggdrasilConfig.authenticateEndpoint = parameters.value("authenticateEndpoint").toString().trimmed();
        if (parameters.contains("refreshEndpoint"))
            data->yggdrasilConfig.refreshEndpoint = parameters.value("refreshEndpoint").toString().trimmed();
        if (parameters.contains("validateEndpoint"))
            data->yggdrasilConfig.validateEndpoint = parameters.value("validateEndpoint").toString().trimmed();
        if (parameters.contains("profileEndpoint"))
            data->yggdrasilConfig.profileEndpoint = parameters.value("profileEndpoint").toString().trimmed();
        if (parameters.contains("oauthTokenEndpoint"))
            data->yggdrasilConfig.oauthTokenEndpoint = parameters.value("oauthTokenEndpoint").toString().trimmed();
        if (parameters.contains("tokenType")) {
            const auto tokenType = parameters.value("tokenType").toString();
            if (tokenType.compare("Standard", Qt::CaseInsensitive) != 0 && tokenType.compare("OAuth", Qt::CaseInsensitive) != 0)
                return ApiResult::failure(QCoreApplication::translate("OperationService", "tokenType must be Standard or OAuth."), 2);
            data->yggdrasilConfig.tokenType =
                tokenType.compare("OAuth", Qt::CaseInsensitive) == 0 ? YggdrasilTokenType::OAuth : YggdrasilTokenType::Standard;
        }
        // A new provider must never receive the previous provider's session.
        if (authUrl != current.authServerUrl || sessionUrl != current.sessionServerUrl ||
            current.authenticateEndpoint != data->yggdrasilConfig.authenticateEndpoint ||
            current.refreshEndpoint != data->yggdrasilConfig.refreshEndpoint ||
            current.validateEndpoint != data->yggdrasilConfig.validateEndpoint ||
            current.profileEndpoint != data->yggdrasilConfig.profileEndpoint ||
            current.tokenType != data->yggdrasilConfig.tokenType) {
            data->yggdrasilToken.token.clear();
            data->yggdrasilToken.refresh_token.clear();
            data->yggdrasilToken.validity = Validity::None;
            data->validity_ = Validity::None;
            data->accountState = AccountState::Expired;
        }
    } else if (data->type == AccountType::UnifiedPass) {
        auto& config = data->unifiedPassConfig;
        const auto id = parameters.value("serverId").toString(config.serverId).trimmed();
        if (!id.isEmpty() && !config.validId(id))
            return ApiResult::failure(QCoreApplication::translate("OperationService", "Invalid UnifiedPass server ID."), 2);
        if (id != config.serverId) {
            config = {};
            config.serverId = id;
            data->unifiedPassToken = {};
            data->validity_ = Validity::None;
            data->accountState = AccountState::Expired;
        }
    } else {
        return ApiResult::failure(
            QCoreApplication::translate("OperationService", "This account type has no editable authentication configuration."), 2);
    }

    *account->accountData() = updated;
    if (!APPLICATION->accounts()->saveList()) {
        *account->accountData() = original;
        return ApiResult::failure("Could not save account configuration.");
    }
    account->changed();
    return ApiResult::success(
        LauncherApiModel::AccountObject(account.get()).snapshot(APPLICATION->accounts()->defaultAccount() == account));
}

// An account may retain the flow after this synchronous operation returns.
// Scope browser signals to the wait and independently guard its stored selector.
bool waitForAuth(LauncherApi& api, AuthFlow* task, UserInteraction& interaction, QString& error)
{
    QObject callbacks;
    if (task) {
        QObject::connect(
            task, &AuthFlow::authorizeWithBrowserWithExtra, &callbacks,
            [&interaction](const QString& url, const QString& code, int expiresIn) { interaction.deviceCode(url, code, expiresIn); });
        QObject::connect(task, &AuthFlow::authorizeWithBrowser, &callbacks,
                         [&interaction](const QUrl& url) { interaction.deviceCode(url.toString(), QString(), 0); });
    }
    return ApiSupport::wait(api, task, interaction, error);
}

bool authenticate(LauncherApi& api,
                  const MinecraftAccountPtr& account,
                  bool deviceCode,
                  const QString& requestedProfile,
                  UserInteraction& interaction,
                  QString& error)
{
    QObject scope;
    const auto selector = [guard = QPointer<QObject>(&scope), &interaction,
                           requestedProfile](const QJsonArray& profiles) -> std::optional<int> {
        if (!guard)
            return std::nullopt;
        if (!requestedProfile.isEmpty()) {
            for (int i = 0; i < profiles.size(); ++i) {
                if (profiles.at(i).toObject().value("id").toString() == requestedProfile)
                    return i;
            }
            return std::nullopt;
        }
        return interaction.selectWithContext(QObject::tr("Select a game profile"), profiles,
                                             QJsonObject{{"type", "profile-selection"}});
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
    return ApiResult::success(
        LauncherApiModel::AccountObject(account.get()).snapshot(APPLICATION->accounts()->defaultAccount() == account));
}

QJsonObject setupMicrosoftProfile(LauncherApi& api, const MinecraftAccountPtr& account, const QString& name, UserInteraction& interaction)
{
    static const QRegularExpression permittedNames("^[a-zA-Z0-9_]{3,16}$");
    if (!permittedNames.match(name).hasMatch())
        return ApiResult::failure(
            QCoreApplication::translate("OperationService", "Minecraft profile names must contain 3-16 letters, digits, or underscores."),
            2);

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
    if (!account || account->accountType() != AccountType::MSA || account->accessToken().isEmpty())
        return ApiResult::failure("An authenticated Microsoft account is required.", 2);
    if (!QRegularExpression("^[A-Za-z0-9_]{3,16}$").match(name).hasMatch())
        return ApiResult::failure("Invalid Minecraft profile name.", 2);
    if (create) {
        if (account->hasProfile())
            return ApiResult::failure("This account already has a Java profile.", 2);
        const auto result = setupMicrosoftProfile(api, account, name, interaction);
        APPLICATION->accounts()->saveList();
        return result;
    }
    auto [request, response] =
        Net::Request::makeByteArray(QUrl("https://api.minecraftservices.com/minecraft/profile/name/" + name + "/available"));
    request->addHeaderProxy(
        std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{ { "Authorization", "Bearer " + account->accessToken().toUtf8() } }));
    request->setNetwork(APPLICATION->network());
    QString error;
    if (!ApiSupport::wait(api, request.get(), interaction, error))
        return ApiResult::failure(error);
    const auto status = QJsonDocument::fromJson(*response).object().value("status").toString();
    if (status.isEmpty())
        return ApiResult::failure("Invalid profile availability response.");
    return ApiResult::success(QJsonObject{ { "name", name }, { "status", status }, { "available", status == "AVAILABLE" } });
}

QJsonObject loginAccount(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    auto type = parameters.value("type").toString().trimmed().toLower();
    if (type == "msa" || type == "microsoft-account")
        type = "microsoft";
    auto* accounts = APPLICATION->accounts();
    if ((type == "yggdrasil" || type == "unified-pass" || type == "littleskin") && !accounts->canAddThirdPartyAccount())
        return ApiResult::failure(
            QCoreApplication::translate("OperationService", "Third-party account creation is unavailable in this developer configuration."),
            2);
    auto username = parameters.value("username").toString().trimmed();
    const bool restrictedOffline = type == "offline" && !accounts->restrictedOfflineName().isEmpty();
    if (username.isEmpty() && type != "microsoft" && type != "littleskin" && !restrictedOffline) {
        const auto value = interaction.input(QCoreApplication::translate("OperationService", "Username"), false);
        if (!value || (type == "unified-pass" ? value->isEmpty() : value->trimmed().isEmpty()))
            return ApiResult::failure(QCoreApplication::translate("OperationService", "A username is required."), 2);
        username = type == "unified-pass" ? *value : value->trimmed();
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
    } else if (type == "littleskin") {
        account = MinecraftAccount::createLittleSkinConnect();
    } else if (type == "yggdrasil" || type == "unified-pass") {
        const auto password = parameters.contains("password")
                                  ? std::optional<QString>(parameters.value("password").toString())
                                  : interaction.input(QCoreApplication::translate("OperationService", "Password"), true);
        if (!password)
            return ApiResult::failure(
                QCoreApplication::translate("OperationService", "A password is required; use an interactive terminal or --password-stdin."),
                2);
        if (type == "yggdrasil") {
            auto authUrl = parameters.value("authUrl").toString();
            auto sessionUrl = parameters.value("sessionUrl").toString();
            const bool managedLocal = parameters.value("managedLocal").toBool();
            if (!managedLocal && authUrl.trimmed().isEmpty()) {
                return ApiResult::failure("authUrl is required for a Yggdrasil account.", 2);
            }
            if (!managedLocal && !YggdrasilAddress::normalize(authUrl, sessionUrl)) {
                return ApiResult::failure("Invalid Yggdrasil address.", 2);
            }
            account = MinecraftAccount::createYggdrasil(
                username, *password, authUrl, sessionUrl, parameters.value("sourceName").toString(),
                parameters.value("refreshEndpoint").toString(), parameters.value("validateEndpoint").toString(),
                parameters.value("authenticateEndpoint").toString(), parameters.value("profileEndpoint").toString(),
                parameters.value("oauthTokenEndpoint").toString(),
                parameters.value("tokenType").toString().compare("OAuth", Qt::CaseInsensitive) == 0 ? YggdrasilTokenType::OAuth
                                                                                                    : YggdrasilTokenType::Standard);
            account->accountData()->yggdrasilConfig.managedLocal = managedLocal;
            if (managedLocal) {
                QJsonObject profile;
                QString localError;
                if (!LocalYggdrasil::instance().ensureProfile(username, *password, profile, localError))
                    return ApiResult::failure(
                        localError.isEmpty()
                            ? QCoreApplication::translate("OperationService", "Could not provision the local verification account.")
                            : localError,
                        2);
                // Keep the launcher account bound to the profile created in the
                // local service even if the first authentication attempt is
                // interrupted. This also lets skin management repair older
                // accounts by name.
                account->accountData()->minecraftProfile.id = profile.value("id").toString();
                account->accountData()->minecraftProfile.name = profile.value("name").toString(username);
            }
        } else {
            const auto serverId = parameters.value("serverId").toString().trimmed();
            if (!UnifiedPassServerConfig::validId(serverId))
                return ApiResult::failure(QCoreApplication::translate("OperationService", "Invalid UnifiedPass server ID."), 2);
            account = MinecraftAccount::createUnifiedPass(username, *password, serverId);
        }
    } else {
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unsupported account type: %1").arg(type), 2);
    }

    if (type != "offline") {
        QString error;
        const bool useDeviceCode = type == "microsoft" && parameters.value("useDeviceCode").toBool(true);
        if (!authenticate(api, account, useDeviceCode, parameters.value("profileId").toString(), interaction, error))
            return ApiResult::failure(error);
        if (type == "littleskin" && !parameters.value("profileId").toString().isEmpty() &&
            parameters.value("profileId").toString() != account->profileId())
            return ApiResult::failure("LittleSkin profile does not match the requested UUID.", 2);
        if (type == "microsoft" && !account->hasProfile()) {
            auto profileName = parameters.value("minecraftProfileName").toString();
            if (profileName.isEmpty()) {
                const auto value =
                    interaction.input(QCoreApplication::translate("OperationService", "New Minecraft Java profile name"), false);
                if (value)
                    profileName = value->trimmed();
            }
            if (profileName.isEmpty())
                return ApiResult::failure(
                    QCoreApplication::translate("OperationService",
                                                "This Microsoft account has no Java profile. Provide minecraftProfileName to create one."),
                    2);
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
    if (!QStringList{ "normal", "offline", "demo" }.contains(modeName))
        return ApiResult::failure("mode must be normal, offline, or demo.", 2);
    const auto profile = parameters.value("profile").toString();
    const auto accountId = parameters.value("account").toString();
    if (!accountId.isEmpty() || !profile.isEmpty()) {
        account = findAccount(accountId.isEmpty() ? profile : accountId);
        if (!account)
            return ApiResult::failure("Selected account missing or ambiguous. Select it again.", 2);
    } else {
        if (instance->settings()->get("UseAccountForInstance").toBool()) {
            account = findAccount(instance->settings()->get("InstanceAccountId").toString());
            if (!account) return ApiResult::failure("Instance account missing or ambiguous. Select it again.", 2);
        } else
            account = APPLICATION->accounts()->defaultAccount();
    }

    const auto offlineName = parameters.value("offlineName").toString();
    auto mode = modeName == "demo" ? LaunchMode::Demo : modeName == "offline" ? LaunchMode::Offline : LaunchMode::Normal;
    if (!offlineName.isEmpty()) {
        if (!QRegularExpression("^[A-Za-z0-9_]{1,16}$").match(offlineName).hasMatch())
            return ApiResult::failure("Invalid offline player name.", 2);
        if (mode != LaunchMode::Demo) {
            mode = LaunchMode::Offline;
            account = MinecraftAccount::createOffline(offlineName);
        }
    }
    if (!account && mode != LaunchMode::Demo && offlineName.isEmpty()) {
        QJsonArray choices;
        auto accounts = APPLICATION->accounts();
        for (int i = 0; i < accounts->count(); ++i)
            choices.append(QJsonObject{ { "id", accounts->at(i)->internalId() }, { "name", accounts->at(i)->profileName() } });
        if (!choices.isEmpty()) {
            const auto selected = interaction.select("Choose the account to launch", choices);
            if (!selected)
                return ApiResult::failure("Account selection cancelled.", 2);
            if (*selected >= 0 && *selected < accounts->count())
                account = accounts->at(*selected);
        }
    }
    if (!account && mode != LaunchMode::Demo)
        return ApiResult::failure(
            QCoreApplication::translate("OperationService", "No account is available. Log in or pass an offline player name."), 2);
    if (account && account->accountType() == AccountType::MSA && !account->hasProfile() && mode == LaunchMode::Normal) {
        auto name = parameters.value("minecraftProfileName").toString();
        if (name.isEmpty()) {
            const auto input = interaction.input("Choose your Minecraft Java profile name", false);
            if (!input)
                return ApiResult::failure("Profile creation cancelled.", 2);
            name = *input;
        }
        const auto result = setupMicrosoftProfile(api, account, name, interaction);
        if (!result.value("ok").toBool())
            return result;
        APPLICATION->accounts()->saveList();
    }

    MinecraftTarget::Ptr target;
    if (!parameters.value("server").toString().isEmpty())
        target.reset(new MinecraftTarget(MinecraftTarget::parse(parameters.value("server").toString(), false)));
    else if (!parameters.value("world").toString().isEmpty())
        target.reset(new MinecraftTarget(MinecraftTarget::parse(parameters.value("world").toString(), true)));

    const auto launchedId = instance->id();
    const auto launchedReference = LauncherApiModel::InstanceObject::referenceFor(instance);
    auto controller = new LaunchController();
    const auto profilerName = parameters.value("profiler").toString();
    if (!profilerName.isEmpty()) {
        const auto profiler = APPLICATION->profilers().value(profilerName);
        if (!profiler) {
            delete controller;
            return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown profiler."), 2);
        }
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
        if (expired->accountData()->yggdrasilConfig.littleSkinConnect) {
            replacement = MinecraftAccount::createLittleSkinConnect();
            replacement->accountData()->yggdrasilConfig.oauthClientId = expired->accountData()->yggdrasilConfig.oauthClientId;
        } else if (expired->accountType() != AccountType::MSA) {
            auto username = requestedUsername;
            const auto data = expired->accountData();
            std::optional<QString> password;
            if (interaction.supportsAccountForm()) {
                const auto& config = data->yggdrasilConfig;
                const bool ygg = expired->accountType() == AccountType::Yggdrasil;
                const auto host = QUrl(config.authServerUrl).host().toLower();
                const bool littleSkin = ygg && (host == "littleskin.cn" || host.endsWith(".littleskin.cn"));
                const QString provider = !ygg ? QStringLiteral("UnifiedPass") : littleSkin ? QStringLiteral("LittleSkin") :
                    config.managedLocal ? QStringLiteral("Luna Local") : QStringLiteral("Yggdrasil");
                const auto answer = interaction.inputWithContext(reason, {
                    { "type", "account-login" }, { "secret", true }, { "provider", provider },
                    { "destination", ygg ? host : data->unifiedPassConfig.serverId }, { "username", username } });
                if (!answer) return nullptr;
                const auto form = QJsonDocument::fromJson(answer->toUtf8()).object();
                username = form.value("username").toString().trimmed();
                password = form.value("password").toString();
                if (username.isEmpty() || password->isEmpty()) return nullptr;
            } else {
                if (username.isEmpty()) {
                    const auto input = interaction.input(QCoreApplication::translate("OperationService", "Username"), false);
                    if (!input) return nullptr;
                    username = input->trimmed();
                }
                password = interaction.input(QCoreApplication::translate("OperationService", "Password"), true);
                if (!password) return nullptr;
            }
            if (expired->accountType() == AccountType::Yggdrasil) {
                const auto& config = data->yggdrasilConfig;
                replacement =
                    MinecraftAccount::createYggdrasil(username, *password, config.authServerUrl, config.sessionServerUrl, config.sourceName,
                                                      config.refreshEndpoint, config.validateEndpoint, config.authenticateEndpoint,
                                                      config.profileEndpoint, config.oauthTokenEndpoint, config.tokenType);
                replacement->accountData()->yggdrasilConfig.managedLocal = config.managedLocal;
            } else {
                const auto& config = data->unifiedPassConfig;
                replacement = MinecraftAccount::createUnifiedPass(username, *password, config.serverId);
            }
        }

        QString error;
        if (!authenticate(api, replacement, replacement->accountType() == AccountType::MSA,
                          replacement->accountData()->yggdrasilConfig.littleSkinConnect ? expired->accountData()->minecraftProfile.id
                                                                                        : requestedProfile,
                          interaction, error)) {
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
        return ApiResult::success(
            QJsonObject{ { "instance", launchedId }, { "instanceReference", launchedReference }, { "pid", pid }, { "detached", true } });
    }
    const bool ok = controller->wasSuccessful();
    const auto error = controller->failReason();
    controller->deleteLater();
    if (!ok)
        return ApiResult::failure(error.isEmpty() ? QCoreApplication::translate("OperationService", "Launch failed.") : error);
    return ApiResult::success(
        QJsonObject{ { "instance", launchedId }, { "instanceReference", launchedReference }, { "pid", pid }, { "detached", false } });
}

}  // namespace

void registerLauncherApiAccounts(LauncherApi& api)
{
    const auto instance = stringProperty("Instance ID, managed name, or display name.");
    const auto account = stringProperty("Account ID or profile name.");

    for (const auto& route : LittleSkin::routes) {
        const bool write = route.method != "GET";
        const bool authenticated = route.name != "announcements";
        QJsonObject properties;
        QJsonArray required;
        if (authenticated) {
            properties["account"] = stringProperty("LittleSkin Connect account internal ID.");
            required.append("account");
        }
        if (write) {
            properties["confirm"] = boolProperty("Confirm this LittleSkin change.");
            required.append("confirm");
        }
        if (route.path.contains("{id}")) {
            properties["id"] = stringProperty("Provider resource ID.");
            required.append("id");
        }
        for (const auto& field : route.fields.split(' ', Qt::SkipEmptyParts)) {
            properties[field] = QStringList{ "name", "category", "q", "type" }.contains(field)
                                    ? stringProperty(field == "type" ? QStringLiteral("skin or cape") : field)
                                    : QJsonObject{ { "type", "integer" }, { "minimum", 1 } };
            if (write && route.name != "players.equip")
                required.append(field);
        }
        api.registerOperation({ "account.littleskin." + route.name, "LittleSkin " + route.method + " /api/" + route.path,
                                objectSchema(properties, required), "accounts", write },
                              [&api, route, authenticated, write](const QJsonObject& args, UserInteraction& interaction) {
                                  if (write && !args.value("confirm").toBool())
                                      return ApiResult::failure("Confirmation required.", 2);
                                  const auto id = args.value("account").toString();
                                  MinecraftAccountPtr owner;
                                  static QSet<QString> active;
                                  if (authenticated) {
                                      owner = findAccount(id);
                                      if (!owner || owner->internalId() != id || !owner->accountData()->yggdrasilConfig.littleSkinConnect)
                                          return ApiResult::failure("Select a LittleSkin Connect account by internal ID.", 2);
                                      if (active.contains(id) || owner->currentTask())
                                          return ApiResult::failure("Account is busy.");
                                      active.insert(id);
                                  }
                                  const auto release = qScopeGuard([&] {
                                      if (authenticated)
                                          active.remove(id);
                                  });
                                  auto task = makeShared<LittleSkin::RequestTask>(owner, route, args);
                                  QString error;
                                  if (!ApiSupport::wait(api, task.get(), interaction, error))
                                      return ApiResult::failure(error);
                                  return ApiResult::success(task->result);
                              });
    }

    api.registerOperation({ "account.list", "List launcher accounts.", objectSchema({}) },
                          [](const QJsonObject&, UserInteraction&) { return listAccounts(); });

    api.registerOperation(
        { "account.profile.check-name", "Check a Minecraft Java profile name before creation.",
          objectSchema({ { "account", account }, { "name", stringProperty("Minecraft profile name.") } }, { "account", "name" }),
          "accounts" },
        [&api](const QJsonObject& parameters, UserInteraction& interaction) {
            return microsoftProfile(api, parameters, interaction, false);
        });

    api.registerOperation(
        { "account.profile.create", "Create a missing Java profile for an authenticated Microsoft account.",
          objectSchema({ { "account", account }, { "name", stringProperty("Minecraft profile name.") } }, { "account", "name" }),
          "accounts", true },
        [&api](const QJsonObject& parameters, UserInteraction& interaction) {
            return microsoftProfile(api, parameters, interaction, true);
        });

    api.registerOperation(
        { "account.login", "Add a launcher account.",
          objectSchema({ { "type", stringProperty("microsoft, offline, yggdrasil, unified-pass, or littleskin.") },
                         { "useDeviceCode", boolProperty("Microsoft login: use a device code (default) or browser authorization (false).") },
                         { "username", stringProperty("username") },
                         { "password", stringProperty("password") },
                         { "authUrl", stringProperty("Domain or full Yggdrasil API URL.") },
                         { "sessionUrl", stringProperty("Optional session server. Defaults to the authentication address.") },
                         { "profileId", stringProperty("profileId") },
                         { "sourceName", stringProperty("sourceName") },
                         { "serverId", stringProperty("serverId") },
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
        [&api](const QJsonObject& parameters, UserInteraction& interaction) { return loginAccount(api, parameters, interaction); });

    api.registerOperation({ "account.configure", "Update non-secret configuration for an existing account.",
                            objectSchema({ { "account", account },
                                           { "authUrl", stringProperty("Yggdrasil authentication URL.") },
                                           { "sessionUrl", stringProperty("Optional session server. Defaults to the authentication address.") },
                                           { "sourceName", stringProperty("Yggdrasil provider name.") },
                                           { "authenticateEndpoint", stringProperty("Yggdrasil authenticate endpoint.") },
                                           { "refreshEndpoint", stringProperty("Yggdrasil refresh endpoint.") },
                                           { "validateEndpoint", stringProperty("Yggdrasil validate endpoint.") },
                                           { "profileEndpoint", stringProperty("Yggdrasil profile endpoint.") },
                                           { "oauthTokenEndpoint", stringProperty("Yggdrasil OAuth token endpoint.") },
                                           { "tokenType", stringProperty("Standard or OAuth.") },
                                           { "serverId", stringProperty("UnifiedPass server ID.") } },
                                         { "account" }) },
                          [](const QJsonObject& parameters, UserInteraction&) { return configureAccount(parameters); });

    api.registerOperation(
        { "account.set-default", "Set or clear the default account.", objectSchema({ { "account", account } }, { "account" }) },
        [](const QJsonObject& parameters, UserInteraction&) { return setDefaultAccount(parameters); });

    api.registerOperation(
        { "account.refresh", "Refresh an account.", objectSchema({ { "account", account } }, { "account" }) },
        [&api](const QJsonObject& parameters, UserInteraction& interaction) { return refreshAccount(api, parameters, interaction); });

    api.registerOperation(
        { "account.remove",
          "Remove an account.",
          objectSchema({ { "account", account }, { "confirm", boolProperty("Confirm removal.") } }, { "account", "confirm" }),
          {},
          true },
        [](const QJsonObject& parameters, UserInteraction&) { return removeAccount(parameters); });

    api.registerOperation(
        { "instance.launch", "Launch an instance.",
          objectSchema(
              { { "instance", instance },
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
        [&api](const QJsonObject& parameters, UserInteraction& interaction) { return launchInstance(api, parameters, interaction); });
}
