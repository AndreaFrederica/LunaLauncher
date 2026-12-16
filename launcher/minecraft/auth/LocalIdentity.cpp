// SPDX-License-Identifier: GPL-3.0-only
#include "LocalIdentity.h"
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QProcess>
#include <QtConcurrent/QtConcurrentRun>
#if defined(Q_OS_WIN) && __has_include(<UserConsentVerifierInterop.h>) && __has_include(<winrt/Windows.Security.Credentials.UI.h>)
#define LUNA_HAS_CONSENT
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Credentials.UI.h>
#include <UserConsentVerifierInterop.h>
#pragma comment(lib, "windowsapp.lib")
#endif

namespace LocalIdentity {
#ifdef Q_OS_MACOS
Result verifyMac(const QString& reason);
#endif
static Result run(quintptr parent, const QString& reason)
{
#ifdef LUNA_HAS_CONSENT
    using namespace winrt::Windows::Security::Credentials::UI;
    const auto window = reinterpret_cast<HWND>(parent);
    DWORD owner = 0;
    if (!window || !GetWindowThreadProcessId(window, &owner) || owner != GetCurrentProcessId()) return Result::Unavailable;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        if (UserConsentVerifier::CheckAvailabilityAsync().get() != UserConsentVerifierAvailability::Available)
            return Result::Unavailable;
        auto interop = winrt::get_activation_factory<UserConsentVerifier, IUserConsentVerifierInterop>();
        winrt::Windows::Foundation::IAsyncOperation<UserConsentVerificationResult> op{nullptr};
        const winrt::hstring message(reason.toStdWString());
        winrt::check_hresult(interop->RequestVerificationForWindowAsync(window,
            static_cast<HSTRING>(winrt::get_abi(message)), winrt::guid_of<decltype(op)>(), winrt::put_abi(op)));
        switch (op.get()) {
            case UserConsentVerificationResult::Verified: return Result::Verified;
            case UserConsentVerificationResult::Canceled: return Result::Cancelled;
            case UserConsentVerificationResult::RetriesExhausted: return Result::Denied;
            default: return Result::Unavailable;
        }
    } catch (const winrt::hresult_error&) { return Result::Unavailable; }
#elif defined(Q_OS_MACOS)
    return verifyMac(reason);
#elif defined(Q_OS_LINUX)
    QProcess check;
    check.setProgram(QStringLiteral("/usr/bin/pkcheck"));
    check.setArguments({"--action-id", "org.lunalauncher.verify-self", "--process",
                        QString::number(QCoreApplication::applicationPid()), "--allow-user-interaction"});
    check.start();
    if (!check.waitForStarted(3000) || !check.waitForFinished(90000) || check.exitStatus() != QProcess::NormalExit)
        return Result::Unavailable;
    switch (check.exitCode()) {
        case 0: return Result::Verified;
        case 1: return Result::Denied;
        case 3: return Result::Cancelled;
        default: return Result::Unavailable;
    }
#else
    return Result::Unavailable;
#endif
}
void verify(QObject* context, quintptr parentWindow, const QString& reason, Completion completion)
{
    auto watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, context, [watcher, completion = std::move(completion)] {
        watcher->deleteLater();
        completion(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([parentWindow, reason] { return run(parentWindow, reason); }));
}
}
