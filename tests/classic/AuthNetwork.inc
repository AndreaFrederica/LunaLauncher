// SPDX-License-Identifier: GPL-3.0-only
#include <QByteArray>
#include <QMetaObject>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTest>
#include "minecraft/auth/AuthFlow.h"
#include "minecraft/auth/AuthNetworkError.h"
#include "minecraft/auth/MinecraftAccount.h"
#include "minecraft/auth/steps/EntitlementsStep.h"
#include "minecraft/auth/steps/LauncherLoginStep.h"
#include "minecraft/auth/steps/MSADeviceCodeStep.h"
#include "minecraft/auth/steps/MinecraftProfileStep.h"
#include "minecraft/auth/steps/XboxAuthorizationStep.h"
#include "minecraft/auth/steps/XboxUserStep.h"
#include "net/Request.h"

#ifndef Q_MOC_RUN
namespace AuthNetworkFixture {
// As in classic/FTB.inc, keep private member access in the test TU. Inject
// only the queue and the completed request; the production slots decide state.
template <class Tag, typename Tag::Type Member>
struct Access {
    friend typename Tag::Type get(Tag) { return Member; }
};
struct Queue {
    using Type = QList<AuthStep::Ptr> AuthFlow::*;
    friend Type get(Queue);
};
template struct Access<Queue, &AuthFlow::m_steps>;

#define L05_REQUEST_FIELD(Name)                           \
    struct Name##Field {                                  \
        using Step = Name;                                \
        using Type = Net::Request::Ptr Step::*;           \
        friend Type get(Name##Field);                     \
    };                                                    \
    template struct Access<Name##Field, &Name::m_request>
L05_REQUEST_FIELD(XboxUserStep);
L05_REQUEST_FIELD(XboxAuthorizationStep);
L05_REQUEST_FIELD(LauncherLoginStep);
L05_REQUEST_FIELD(EntitlementsStep);
L05_REQUEST_FIELD(MinecraftProfileStep);
L05_REQUEST_FIELD(MSADeviceCodeStep);
#undef L05_REQUEST_FIELD

struct Reply final : Net::Request {
    Reply(QNetworkReply::NetworkError errorCode, int httpStatus) : code(errorCode), http(httpStatus) {}
    QNetworkReply::NetworkError error() const override { return code; }
    int replyStatusCode() const override { return http; }
    QString errorString() const override { return QStringLiteral("synthetic reply"); }
    void start() override { QFAIL("Synthetic authentication must not dispatch a request"); }
    bool abort() override { ++abortCalls; return true; }
    QNetworkReply::NetworkError code;
    int http;
    int abortCalls = 0;
};

template <class Step>
struct Held final : Step {
    using Step::Step;
    void perform() override { ++starts; }
    int starts = 0;
};

template <class Field, class... Args>
auto held(const Net::Request::Ptr& reply, Args... args)
{
    auto step = makeShared<Held<typename Field::Step>>(args...);
    step.get()->*get(Field{}) = reply;
    return step;
}

inline bool deliver(AuthStep* step, QByteArray body, const char* slot = "onRequestDone")
{
    QByteArray* response = &body;
    return QMetaObject::invokeMethod(step, slot, Qt::DirectConnection, Q_ARG(QByteArray*, response));
}

// Construct an empty queue without creating a browser callback listener.
// Restore MSA before start so MinecraftAccount handles real MSA failures.
// A blank profile has no snapshot key, so no local cache service is contacted.
inline shared_qobject_ptr<AuthFlow> refresh(const MinecraftAccountPtr& account, const QList<AuthStep::Ptr>& steps)
{
    auto* data = account->accountData();
    data->type = AccountType::Offline;
    auto flow = account->refresh();
    data->type = AccountType::MSA;
    flow.get()->*get(Queue{}) = steps;
    return flow;
}

inline MinecraftAccountPtr account()
{
    auto result = MinecraftAccount::createBlankMSA();
    auto* data = result->accountData();
    data->msaToken.token = QStringLiteral("fixture-access");
    data->msaToken.refresh_token = QStringLiteral("fixture-refresh");
    data->msaToken.validity = Validity::Certain;
    data->minecraftEntitlement = { true, false, Validity::Assumed };
    data->offlineReason = AuthNetworkError::classify(QNetworkReply::ServiceUnavailableError, 503);
    data->errorString = QStringLiteral("previous failure");
    return result;
}
}  // namespace AuthNetworkFixture
#endif

// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::authNetworkClassification_data()
{
    using K = AuthNetworkError::Kind;
    using R = QNetworkReply;
    QTest::addColumn<int>("code");
    QTest::addColumn<int>("status");
    QTest::addColumn<bool>("xbox");
    QTest::addColumn<int>("kind");
    auto row = [](const char* tag, R::NetworkError error, int http, K expected, bool xboxEndpoint = false) {
        QTest::newRow(tag) << int(error) << http << xboxEndpoint << int(expected);
    };
    row("success", R::NoError, 200, K::None);
    row("dns", R::HostNotFoundError, 0, K::Network);
    row("refused", R::ConnectionRefusedError, -1, K::Network);
    row("timeout", R::TimeoutError, 0, K::Network);
    row("tls", R::SslHandshakeFailedError, 0, K::Network);
    row("cancel-not-offline", R::OperationCanceledError, 0, K::Application);
    row("qt-internal", R::InternalServerError, 0, K::Service);
    row("qt-not-implemented", R::OperationNotImplementedError, -1, K::Service);
    row("qt-unavailable", R::ServiceUnavailableError, 0, K::Service);
    row("qt-unknown-server", R::UnknownServerError, 0, K::Service);
    row("http-first-500", R::UnknownContentError, 500, K::Service);
    row("http-first-503", R::NoError, 503, K::Service);
    row("http-first-504", R::TimeoutError, 504, K::Service);
    row("http-first-401", R::UnknownServerError, 401, K::Application, true);
    row("http-first-429", R::NoError, 429, K::Application);
    row("denied-standard", R::ContentAccessDenied, 0, K::Application);
    row("denied-xbox", R::ContentAccessDenied, 0, K::Service, true);
    row("403-standard", R::ContentAccessDenied, 403, K::Application);
    row("403-xbox", R::NoError, 403, K::Service, true);
    row("404-xbox", R::ContentAccessDenied, 404, K::Application, true);
}

void ClassicWorkflowTest::authNetworkClassification()
{
    QFETCH(int, code);
    QFETCH(int, status);
    QFETCH(bool, xbox);
    QFETCH(int, kind);
    using K = AuthNetworkError::Kind;
    using E = AuthNetworkError::Endpoint;
    const auto error = static_cast<QNetworkReply::NetworkError>(code);
    const auto result = AuthNetworkError::classify(error, status, xbox ? E::Xbox : E::Standard);
    QCOMPARE(int(result.kind), kind);
    QCOMPARE(result.offline(), kind == int(K::Network) || kind == int(K::Service));
    QCOMPARE(result.error, error);
    if (kind != int(K::None))
        QCOMPARE(result.httpStatus, status);
    if (kind == int(K::Network)) {
        QVERIFY(result.description().contains(QString::number(code)));
        QVERIFY(result.description() != AuthNetworkError::classify(QNetworkReply::UnknownServerError, 0).description());
    }
    if (kind == int(K::Service)) {
        QVERIFY(!result.description().isEmpty());
        if (status >= 400)
            QVERIFY(result.description().contains(QString::number(status)));
    }
}

void ClassicWorkflowTest::authNetworkRefresh_data()
{
    using S = AccountState;
    using K = AuthNetworkError::Kind;
    using R = QNetworkReply;
    QTest::addColumn<QString>("stage");
    QTest::addColumn<int>("code");
    QTest::addColumn<int>("status");
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<int>("expectedState");
    QTest::addColumn<int>("offlineKind");
    auto row = [](const char* tag, const char* step, R::NetworkError error, int http, QByteArray json, S state, K cause = {}) {
        QTest::newRow(tag) << QString::fromLatin1(step) << int(error) << http << json << int(state) << int(cause);
    };
    const QByteArray rejection = R"({"XErr":2148916235})";
    const QByteArray owned = R"({"items":[{"name":"game_minecraft"},{"name":"product_minecraft"}]})";
    row("device-dns", "device", R::HostNotFoundError, 0, {}, S::Errored);
    row("device-service", "device", R::ServiceUnavailableError, 503, R"({"error":"unavailable"})", S::Errored);
    row("user-dns", "user", R::HostNotFoundError, 0, {}, S::Offline, K::Network);
    row("user-ip-block", "user", R::ContentAccessDenied, 403, "not JSON", S::Offline, K::Service);
    row("user-rejected", "user", R::ContentAccessDenied, 403, rejection, S::Errored);
    row("xsts-401", "xsts", R::AuthenticationRequiredError, 401, rejection, S::Errored);
    row("xsts-401-invalid-json", "xsts", R::AuthenticationRequiredError, 401, "{", S::Errored);
    row("xsts-403-rejected", "xsts", R::ContentAccessDenied, 403, rejection, S::Errored);
    row("xsts-denied-rejected", "xsts", R::ContentAccessDenied, 0, rejection, S::Errored);
    row("xsts-403-ip-block", "xsts", R::NoError, 403, "{}", S::Offline, K::Service);
    row("xsts-gateway", "xsts", R::UnknownServerError, 504, {}, S::Offline, K::Service);
    row("login-403", "login", R::ContentAccessDenied, 403, {}, S::Errored);
    row("login-qt-service", "login", R::ServiceUnavailableError, 0, {}, S::Offline, K::Service);
    row("profile-401", "profile", R::AuthenticationRequiredError, 401, {}, S::Expired);
    row("profile-403", "profile", R::ContentAccessDenied, 403, {}, S::Expired);
    row("profile-404", "profile", R::ContentNotFoundError, 404, {}, S::Online);
    row("profile-503-not-404", "profile", R::ContentNotFoundError, 503, {}, S::Offline, K::Service);
    row("ownership-timeout", "ownership", R::TimeoutError, 0, owned, S::Offline, K::Network);
    row("ownership-500", "ownership", R::NoError, 500, owned, S::Offline, K::Service);
    row("ownership-401", "ownership", R::NoError, 401, owned, S::Expired);
    row("ownership-403", "ownership", R::ContentAccessDenied, 403, owned, S::Expired);
    row("ownership-429", "ownership", R::UnknownContentError, 429, owned, S::Errored);
    row("ownership-malformed", "ownership", R::NoError, 200, "{", S::Errored);
    row("ownership-no-items", "ownership", R::NoError, 200, "{}", S::Errored);
    row("ownership-empty", "ownership", R::NoError, 200, R"({"items":[]})", S::Online);
    row("ownership-game-only", "ownership", R::NoError, 200, R"({"items":[{"name":"game_minecraft"}]})", S::Online);
    row("ownership-product-only", "ownership", R::NoError, 200, R"({"items":[{"name":"product_minecraft"}]})", S::Online);
    row("ownership-full", "ownership", R::NoError, 200, owned, S::Online);
}

void ClassicWorkflowTest::authNetworkRefresh()
{
    QFETCH(QString, stage);
    QFETCH(int, code);
    QFETCH(int, status);
    QFETCH(QByteArray, body);
    QFETCH(int, expectedState);
    QFETCH(int, offlineKind);
    namespace F = AuthNetworkFixture;
    auto account = F::account();
    auto* data = account->accountData();
    QVERIFY(data->profileId().isEmpty());
    data->minecraftProfile.name = QStringLiteral("cached-name");
    const auto error = static_cast<QNetworkReply::NetworkError>(code);
    const auto reply = makeShared<F::Reply>(error, status);
    AuthStep::Ptr step;
    if (stage == "device")
        step = F::held<F::MSADeviceCodeStepField>(reply, data);
    else if (stage == "user")
        step = F::held<F::XboxUserStepField>(reply, data);
    else if (stage == "xsts")
        step = F::held<F::XboxAuthorizationStepField>(reply, data, &data->mojangservicesToken,
                                                       QStringLiteral("fixture"), QStringLiteral("Mojang"));
    else if (stage == "login")
        step = F::held<F::LauncherLoginStepField>(reply, data);
    else if (stage == "profile")
        step = F::held<F::MinecraftProfileStepField>(reply, data);
    else if (stage == "ownership")
        step = F::held<F::EntitlementsStepField>(reply, data);
    QVERIFY(step);
    QSignalSpy activity(account.get(), &MinecraftAccount::activityChanged);
    const auto flow = F::refresh(account, { step });
    QCOMPARE(data->offlineReason.kind, AuthNetworkError::Kind::None);
    QVERIFY(data->lastError().isEmpty());
    QSignalSpy failed(flow.get(), &Task::failed), succeeded(flow.get(), &Task::succeeded);
    QSignalSpy aborted(flow.get(), &Task::aborted), finished(flow.get(), &Task::finished);
    // Count the step separately: AuthFlow suppresses duplicate completions.
    QList<AccountTaskState> results;
    QObject receiver;
    connect(step.get(), &AuthStep::finished, &receiver, [&](AccountTaskState state, const QString&) { results.append(state); });
    flow->start();
    QVERIFY(flow->isRunning());
    QCOMPARE(data->accountState, AccountState::Working);
    QVERIFY(F::deliver(step.get(), body, stage == "device" ? "deviceAuthorizationFinished" : "onRequestDone"));
    const auto expected = static_cast<AccountState>(expectedState);
    const bool ok = expected == AccountState::Online;
    const bool hard = expected == AccountState::Expired;
    const bool offline = expected == AccountState::Offline;
    const auto stepState = ok ? AccountTaskState::STATE_WORKING : hard ? AccountTaskState::STATE_FAILED_HARD
                          : offline ? AccountTaskState::STATE_OFFLINE : AccountTaskState::STATE_FAILED_SOFT;
    QCOMPARE(results.size(), 1);
    QCOMPARE(results.first(), stepState);
    QCOMPARE(flow->taskState(), ok ? AccountTaskState::STATE_SUCCEEDED : stepState);
    QCOMPARE(flow->getState(), ok ? Task::State::Succeeded : Task::State::Failed);
    QCOMPARE(account->accountState(), expected);
    QVERIFY(!account->isActive());
    QCOMPARE(activity.count(), 2);
    QCOMPARE(activity.first().first().toBool(), true);
    QCOMPARE(activity.last().first().toBool(), false);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(failed.count(), ok ? 0 : 1);
    QCOMPARE(succeeded.count(), ok ? 1 : 0);
    QCOMPARE(aborted.count(), 0);
    QCOMPARE(data->lastError(), flow->failReason());
    QCOMPARE(data->lastError().isEmpty(), ok);
    if (!ok)
        QCOMPARE(failed.first().first().toString(), data->lastError());
    QCOMPARE(int(data->offlineReason.kind), offlineKind);
    if (offline) {
        QCOMPARE(data->offlineReason.error, error);
        QCOMPARE(data->offlineReason.httpStatus, status);
        QCOMPARE(flow->getStatus(), data->offlineReason.description());
        QVERIFY(data->lastError().startsWith(data->offlineReason.description()));
    } else {
        QCOMPARE(data->offlineReason.error, QNetworkReply::NoError);
        QCOMPARE(data->offlineReason.httpStatus, 0);
    }
    if (stage == "device") {
        // Interactive device authorization reports the cause, but does not offer a cached login.
        QCOMPARE(data->lastError(), AuthNetworkError::classify(error, status).description());
    }
    if (stage == "xsts" && body.contains("XErr"))
        QCOMPARE(data->lastError(), XboxAuthorizationStep::tr("Xbox Live is not available in your country. You've been blocked."));
    QCOMPARE(data->msaToken.token, hard ? QString() : QStringLiteral("fixture-access"));
    QCOMPARE(data->msaToken.refresh_token, hard ? QString() : QStringLiteral("fixture-refresh"));
    QCOMPARE(data->msaToken.validity, hard ? Validity::None : Validity::Certain);
    if (stage == "ownership" && ok) {
        QCOMPARE(data->minecraftEntitlement.ownsMinecraft, body.contains("product_minecraft"));
        QCOMPARE(data->minecraftEntitlement.canPlayMinecraft, body.contains("game_minecraft"));
        QCOMPARE(data->minecraftEntitlement.validity, Validity::Certain);
    } else {
        QCOMPARE(data->minecraftEntitlement.ownsMinecraft, true);
        QCOMPARE(data->minecraftEntitlement.canPlayMinecraft, false);
        QCOMPARE(data->minecraftEntitlement.validity, Validity::Assumed);
    }
    QCOMPARE(data->minecraftProfile.name, stage == "profile" && ok ? QString() : QStringLiteral("cached-name"));
}

void ClassicWorkflowTest::authNetworkCancel()
{
    namespace F = AuthNetworkFixture;
    auto account = F::account();
    auto* data = account->accountData();
    const auto reply = makeShared<F::Reply>(QNetworkReply::NoError, 200);
    const auto device = F::held<F::MSADeviceCodeStepField>(reply, data);
    const auto next = F::held<F::EntitlementsStepField>(reply, data);
    QSignalSpy activity(account.get(), &MinecraftAccount::activityChanged);
    const auto flow = F::refresh(account, { device, next });
    QSignalSpy failed(flow.get(), &Task::failed), succeeded(flow.get(), &Task::succeeded);
    QSignalSpy aborted(flow.get(), &Task::aborted), finished(flow.get(), &Task::finished);
    QSignalSpy browser(device.get(), &MSADeviceCodeStep::authorizeWithBrowser);
    QList<AccountTaskState> deviceResults;
    QObject receiver;
    connect(device.get(), &AuthStep::finished, &receiver, [&](AccountTaskState state, const QString&) { deviceResults.append(state); });
    flow->start();
    QCOMPARE(device->starts, 1);
    QVERIFY(account->isActive());
    QCOMPARE(data->accountState, AccountState::Working);
    QVERIFY(flow->abort());  // Device abort emits a synchronous step failure.
    QVERIFY(!flow->abort());
    QCOMPARE(reply->abortCalls, 1);
    QCOMPARE(deviceResults.size(), 1);
    QCOMPARE(deviceResults.first(), AccountTaskState::STATE_FAILED_SOFT);
    QCOMPARE(next->starts, 0);
    QCOMPARE(flow->getState(), Task::State::AbortedByUser);
    QCOMPARE(data->accountState, AccountState::Unchecked);
    QVERIFY(!account->isActive());
    QCOMPARE(activity.count(), 2);
    QCOMPARE(activity.last().first().toBool(), false);
    // Reuse the same account. Late success, failure and device callbacks
    // from the first flow must not finish this refresh or replace tokens.
    const auto retry = F::refresh(account, { next });
    retry->start();
    QCOMPARE(next->starts, 1);
    QVERIFY(F::deliver(device.get(), R"({"device_code":"d","user_code":"u","verification_uri":"https://example.invalid","expires_in":600})",
                       "deviceAuthorizationFinished"));
    QVERIFY(F::deliver(device.get(), R"({"access_token":"late","refresh_token":"late","expires_in":3600})", "authenticationFinished"));
    QCOMPARE(deviceResults.size(), 1);
    device->finished(AccountTaskState::STATE_WORKING, QStringLiteral("late success"));
    device->finished(AccountTaskState::STATE_FAILED_HARD, QStringLiteral("late rejection"));
    QCOMPARE(browser.count(), 0);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(aborted.count(), 1);
    QCOMPARE(succeeded.count(), 0);
    QCOMPARE(failed.count(), 0);
    QCOMPARE(next->starts, 1);
    QVERIFY(retry->isRunning());
    QCOMPARE(data->accountState, AccountState::Working);
    QCOMPARE(account->currentTask().get(), retry.get());
    QCOMPARE(data->msaToken.token, QStringLiteral("fixture-access"));
    QCOMPARE(data->msaToken.refresh_token, QStringLiteral("fixture-refresh"));
    QCOMPARE(data->msaToken.validity, Validity::Certain);
    QCOMPARE(data->offlineReason.kind, AuthNetworkError::Kind::None);
    QVERIFY(data->lastError().isEmpty());
    QVERIFY(F::deliver(next.get(), R"({"items":[]})"));
    QCOMPARE(retry->getState(), Task::State::Succeeded);
    QCOMPARE(data->accountState, AccountState::Online);
    QVERIFY(!account->isActive());
    QCOMPARE(activity.count(), 4);
}
