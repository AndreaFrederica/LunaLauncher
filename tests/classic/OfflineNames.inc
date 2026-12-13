// SPDX-License-Identifier: GPL-3.0-only
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>
#include <memory>

#include "Application.h"
#include "LaunchController.h"
#include "minecraft/auth/AuthSession.h"
#include "settings/SettingsObject.h"
#include "ui/dialogs/ChooseOfflineNameDialog.h"

#ifndef Q_MOC_RUN
namespace OfflineNameFixture {
// Exercise the real prompt without running login(), refreshing an account or starting a game.
template <class Tag, typename Tag::Type Member>
struct Access {
    friend typename Tag::Type get(Tag) { return Member; }
};
struct Actual {
    using Type = LaunchMode LaunchController::*;
    friend Type get(Actual);
};
struct Session {
    using Type = AuthSessionPtr LaunchController::*;
    friend Type get(Session);
};
struct Prompt {
    using Type = QString (LaunchController::*)(const QString&, bool*) const;
    friend Type get(Prompt);
};
template struct Access<Actual, &LaunchController::m_actualLaunchMode>;
template struct Access<Session, &LaunchController::m_session>;
template struct Access<Prompt, &LaunchController::askOfflineName>;
}  // namespace OfflineNameFixture
#endif

void ClassicWorkflowTest::offlineNameValidation()
{
    ChooseOfflineNameDialog dialog(QStringLiteral("L05"));
    auto* edit = dialog.findChild<QLineEdit*>("usernameTextBox");
    auto* allow = dialog.findChild<QCheckBox*>("allowInvalidUsernames");
    auto* buttons = dialog.findChild<QDialogButtonBox*>("buttonBox");
    QVERIFY(edit && allow && buttons);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    QVERIFY(ok && !ok->isEnabled());
    QVERIFY(!allow->isChecked());
    QVERIFY(edit->validator());

    // Programmatic prefill must be checked too, including names saved while opted out.
    for (const auto& invalid : QStringList{ "", "a", "ab", "12345678901234567", "Bad-Name", "A B", QStringLiteral("玩家名") }) {
        dialog.setUsername(invalid);
        QCOMPARE(dialog.getUsername(), invalid);
        QVERIFY2(!ok->isEnabled(), qPrintable(invalid));
    }
    dialog.setUsername("a_9");
    QVERIFY(ok->isEnabled());
    dialog.setUsername("Aa_1234567890123");
    QVERIFY(ok->isEnabled());
    QTest::keyClicks(edit, "x");
    QCOMPARE(dialog.getUsername(), QStringLiteral("Aa_1234567890123"));

    // Exercise the textEdited connection, not only setUsername().
    edit->selectAll();
    QTest::keyClicks(edit, "ab");
    QCOMPARE(dialog.getUsername(), QStringLiteral("ab"));
    QVERIFY(!ok->isEnabled());
    QTest::keyClicks(edit, "_-");
    QCOMPARE(dialog.getUsername(), QStringLiteral("ab_"));
    QVERIFY(ok->isEnabled());
    QTest::keyClick(edit, Qt::Key_Backspace);
    QVERIFY(!ok->isEnabled());

    allow->click();
    QVERIFY(!edit->validator());
    QVERIFY(ok->isEnabled());
    QTest::keyClicks(edit, "-name");
    QCOMPARE(dialog.getUsername(), QStringLiteral("ab-name"));
    allow->click();
    QVERIFY(edit->validator());
    QCOMPARE(dialog.getUsername(), QStringLiteral("ab-name"));
    QVERIFY(!ok->isEnabled());
    allow->click();
    QVERIFY(ok->isEnabled());
    edit->selectAll();
    QTest::keyClick(edit, Qt::Key_Backspace);
    QVERIFY(dialog.getUsername().isEmpty());
    QVERIFY(!ok->isEnabled());
}

void ClassicWorkflowTest::offlineNamePrompt_data()
{
    QTest::addColumn<QString>("mode");
    QTest::addColumn<QString>("saved");
    QTest::addColumn<QString>("edited");
    QTest::addColumn<bool>("accept");
    QTest::addColumn<bool>("optOut");
    QTest::addColumn<bool>("prefillAllowed");
    auto row = [](const char* tag, QString scenario, QString previous, QString input,
                  bool confirm, bool allowInvalid = false, bool validPrefill = true) {
        QTest::newRow(tag) << scenario << previous << input << confirm << allowInvalid << validPrefill;
    };
    row("profile-default", "offline", "", "New_Name", true);
    row("saved-takes-priority", "offline", "Previous", "Replacement", true);
    row("cancel-keeps-saved", "offline", "Previous", "Discarded", false);
    row("opt-out-save", "offline", "", "Local-Name", true, true);
    row("invalid-saved-needs-opt-in", "offline", "Local-Name", "ValidAgain", true, false, false);
    row("demo", "demo", "", "Demo_Name", true);
    row("network-fallback", "network", "", "Discarded", false);
    row("service-fallback", "service", "Previous", "Fallback_1", true);
}

void ClassicWorkflowTest::offlineNamePrompt()
{
    QFETCH(QString, mode);
    QFETCH(QString, saved);
    QFETCH(QString, edited);
    QFETCH(bool, accept);
    QFETCH(bool, optOut);
    QFETCH(bool, prefillAllowed);
    auto* settings = APPLICATION->settings();
    const auto previous = settings->get("LastOfflinePlayerName");
    const auto restore = qScopeGuard([&] { settings->set("LastOfflinePlayerName", previous); });
    settings->set("LastOfflinePlayerName", saved);

    QWidget parent;
    LaunchController controller;
    controller.setParentWidget(&parent);
    controller.setHeadless(false);
    const auto actual = mode == "demo" ? LaunchMode::Demo : LaunchMode::Offline;
    const bool fallback = mode == "network" || mode == "service";
    controller.setLaunchMode(fallback ? LaunchMode::Normal : actual);
    controller.*get(OfflineNameFixture::Actual{}) = actual;
    auto session = std::make_shared<AuthSession>();
    // Even a stale service error must not leak into explicit offline or demo prompts.
    session->offlineReason = mode == "network" ? AuthNetworkError::classify(QNetworkReply::HostNotFoundError, 0)
                                               : AuthNetworkError::classify(QNetworkReply::ServiceUnavailableError, 503);
    controller.*get(OfflineNameFixture::Session{}) = session;
    const auto profile = mode == "demo" ? QStringLiteral("Player") : QStringLiteral("Profile_1");
    const auto expectedName = saved.isEmpty() ? profile : saved;
    QString expectedTitle = LaunchController::tr("Player name");
    QString expectedMessage;
    if (fallback) {
        expectedTitle = mode == "network" ? LaunchController::tr("Network connection failed")
                                         : LaunchController::tr("Authentication service unavailable");
        expectedMessage = session->offlineReason.description() + QStringLiteral("\n\n");
    }
    expectedMessage += mode == "demo" ? LaunchController::tr("Choose your demo mode player name")
                                     : LaunchController::tr("Choose your offline mode player name");

    // Inspect the modal created by askOfflineName. Always close it on fixture
    // failure so a missing widget or disabled button cannot block the suite.
    QString title, message, prefill, input;
    bool inspected = false, initiallyAllowed = false, initiallyChecked = false, enabled = false;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &parent, [&] {
        auto* dialog = parent.findChild<ChooseOfflineNameDialog*>();
        if (!dialog || !dialog->isVisible())
            return;
        driver.stop();
        auto* label = dialog->findChild<QLabel*>("label");
        auto* edit = dialog->findChild<QLineEdit*>("usernameTextBox");
        auto* allow = dialog->findChild<QCheckBox*>("allowInvalidUsernames");
        auto* box = dialog->findChild<QDialogButtonBox*>("buttonBox");
        auto* ok = box ? box->button(QDialogButtonBox::Ok) : nullptr;
        auto* cancel = box ? box->button(QDialogButtonBox::Cancel) : nullptr;
        if (!label || !edit || !allow || !ok || !cancel) {
            dialog->reject();
            return;
        }
        inspected = true;
        title = dialog->windowTitle();
        message = label->text();
        prefill = dialog->getUsername();
        initiallyAllowed = ok->isEnabled();
        initiallyChecked = allow->isChecked();
        if (optOut)
            allow->click();
        edit->selectAll();
        QTest::keyClicks(edit, edited);
        input = dialog->getUsername();
        enabled = ok->isEnabled();
        (accept ? ok : cancel)->click();
    });
    bool timedOut = false;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    connect(&watchdog, &QTimer::timeout, &parent, [&] {
        timedOut = true;
        if (auto* modal = parent.findChild<QDialog*>())
            modal->reject();
    });
    watchdog.start(3000);
    driver.start(10);
    bool accepted = !accept;
    const auto result = (controller.*get(OfflineNameFixture::Prompt{}))(profile, &accepted);
    driver.stop();
    watchdog.stop();
    QVERIFY(!timedOut);
    QVERIFY(inspected);
    QCOMPARE(title, expectedTitle);
    QCOMPARE(message, expectedMessage);
    QCOMPARE(prefill, expectedName);
    QVERIFY(!initiallyChecked);
    QCOMPARE(initiallyAllowed, prefillAllowed);
    QCOMPARE(input, edited);
    QVERIFY(enabled);
    QCOMPARE(accepted, accept);
    QCOMPARE(result, accept ? edited : QString());
    QCOMPARE(settings->get("LastOfflinePlayerName").toString(), accept ? edited : saved);
}
