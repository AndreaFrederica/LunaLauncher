// SPDX-License-Identifier: GPL-3.0-only
#include "LocalIdentity.h"
#include "LocalYggdrasil.h"
#include "AccountData.h"
#include "MinecraftUuid.h"
#include <QThread>
#include <QApplication>
#include <QDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QLabel>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QRandomGenerator>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopedValueRollback>
#include <QSettings>
#include <QUuid>
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincred.h>
#pragma comment(lib,"advapi32.lib")
#elif defined(Q_OS_MACOS)
#include <Security/Security.h>
#endif
namespace LocalIdentity {
static bool busy = false;
static bool hasDesktop()
{
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    return app && QThread::currentThread() == app->thread() && QApplication::platformName() != "offscreen"
        && QApplication::platformName() != "minimal";
}
static QString tr(const char* text) { return QCoreApplication::translate("LocalIdentity", text); }
enum class Vault { Read, Write, Remove };
static bool vault(Vault action, const QString& key, QByteArray& data)
{
#ifdef Q_OS_WIN
    auto target = key.toStdWString();
    if (action == Vault::Remove) return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
    if (action == Vault::Write) {
        CREDENTIALW c{};
        c.Type = CRED_TYPE_GENERIC;
        c.TargetName = target.data();
        c.Persist = CRED_PERSIST_LOCAL_MACHINE;
        c.CredentialBlob = reinterpret_cast<LPBYTE>(data.data());
        c.CredentialBlobSize = static_cast<DWORD>(data.size());
        return CredWriteW(&c, 0);
    }
    PCREDENTIALW c = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &c)) return false;
    data = QByteArray(reinterpret_cast<char*>(c->CredentialBlob), c->CredentialBlobSize);
    CredFree(c);
    return data.size() == 64;
#elif defined(Q_OS_MACOS)
    const auto name = key.toUtf8();
    const char service[] = "org.lunalauncher.local";
    UInt32 size = 0;
    void* bytes = nullptr;
    SecKeychainItemRef item = nullptr;
    auto status = SecKeychainFindGenericPassword(nullptr, sizeof(service)-1, service, name.size(), name.data(), &size, &bytes, &item);
    if (status == errSecItemNotFound && action == Vault::Write)
        return SecKeychainAddGenericPassword(nullptr,sizeof(service)-1,service,name.size(),name.data(),data.size(),data.data(),nullptr) == errSecSuccess;
    if (status != errSecSuccess) return false;
    if (action == Vault::Read) data = QByteArray(static_cast<char*>(bytes),size);
    if (action == Vault::Write) status = SecKeychainItemModifyAttributesAndData(item,nullptr,data.size(),data.data());
    if (action == Vault::Remove) status = SecKeychainItemDelete(item);
    SecKeychainItemFreeContent(nullptr,bytes);
    CFRelease(item);
    return status == errSecSuccess && (action != Vault::Read || data.size() == 64);
#elif defined(Q_OS_LINUX)
    QProcess p;
    QStringList args;
    if (action == Vault::Write) args << "store" << "--label=Luna Launcher";
    else args << (action == Vault::Read ? "lookup" : "clear");
    args << "luna-device" << key;
    p.start("/usr/bin/secret-tool",args);
    if (!p.waitForStarted()) return false;
    if (action == Vault::Write) p.write(data);
    p.closeWriteChannel();
    if (!p.waitForFinished(30000) || p.exitStatus()!=QProcess::NormalExit || p.exitCode()) return false;
    if (action == Vault::Read) data = p.readAllStandardOutput().trimmed();
    return action != Vault::Read || data.size()==64;
#else
    return false;
#endif
}
static QString slot(const QString& uid)
{
    const auto root = LocalYggdrasil::instance().dataDirectory();
    return "LunaLauncher/" + QString::fromLatin1(QCryptographicHash::hash((root+"/"+uid).toUtf8(),QCryptographicHash::Sha256).toHex());
}
static bool consent(QWidget* owner, const QString& message)
{
    QDialog window(owner);
    window.setWindowTitle(tr("Luna Launcher — local account"));
    auto* layout = new QVBoxLayout(&window);
    auto* label = new QLabel(message, &window);
    label->setTextFormat(Qt::PlainText);
    layout->addWidget(label);
    window.setWindowModality(Qt::ApplicationModal);
    window.show();
    Result result = Result::Unavailable;
    verify(&window, quintptr(window.winId()), message, [&](Result response) {
        result = response;
        window.accept();
    });
    return window.exec() == QDialog::Accepted && result == Result::Verified;
}
static bool send(const QString& uid, const QString& op, const QString& proof, const QString& value, QJsonObject& out, QString& error)
{
    const QJsonObject body{{"operation",op},{"userId",uid},{"proof",proof},{"value",value}};
    return LocalYggdrasil::instance().request("POST","launcher/device",QJsonDocument(body).toJson(QJsonDocument::Compact),out,error)
        && (op == "login" ? !out.value("accessToken").toString().isEmpty() && !out.value("clientToken").toString().isEmpty() : out.value("ok").toBool());
}
bool manage(QWidget* parent, const QString& requested, QString& error)
{
    if (!hasDesktop() || busy) {
        error = tr("Open Luna on the desktop to manage trusted devices.");
        return false;
    }
    QScopedValueRollback<bool> guard(busy,true);
    QJsonArray users;
    if (!LocalYggdrasil::instance().listUsers(users,error)) return false;
    QMap<QString,QString> choices;
    for (auto entry: users) {
        const auto user = entry.toObject();
        const auto id = user.value("id").toString();
        const auto name = user.value("username").toString();
        if (!id.isEmpty() && !name.startsWith("snapshot-") && (requested.isEmpty() || requested == id)) choices.insert(name + " · " + id,id);
    }
    const auto title = tr("Trusted device");
    if (choices.isEmpty()) { error = tr("No local account available."); return false; }
    bool accepted = false;
    const auto name = requested.isEmpty() ? QInputDialog::getItem(parent,title,tr("Local account"),choices.keys(),0,false,&accepted) : choices.firstKey();
    if ((requested.isEmpty() && !accepted) || !choices.contains(name)) return false;
    const auto uid = choices.value(name);
    const auto key = slot(uid);
    QSettings settings("LunaLauncher","TrustedDevices");
    const auto prior = settings.value(key).toString();
    QStringList actions{tr("Bind this device (replaces previous binding)"),tr("Change password and revoke access"),tr("Remove binding and revoke sessions"),tr("Remove binding with account password")};
    if (prior.isEmpty()) actions = {actions.first(),actions.last()};
    const auto selected = QInputDialog::getItem(parent,title,name,actions,0,false,&accepted);
    if (!accepted || selected.isEmpty()) return false;
    const QString op = selected == actions.first() ? "bind" : selected == actions.last() ? "forget-password" : actions.indexOf(selected)==1 ? "change" : "forget";
    QString proof, value;
    if (op == "bind" || op == "forget-password") {
        proof = QInputDialog::getText(parent,title,tr("Current account password"),QLineEdit::Password);
        if (proof.isEmpty()) return false;
    }
    if (op == "change") {
        value = QInputDialog::getText(parent,title,tr("New password (at least 8 bytes)"),QLineEdit::Password);
        if (value.isEmpty()) return false;
        if (value.toUtf8().size()<8 || value!=QInputDialog::getText(parent,title,tr("Confirm password"),QLineEdit::Password)) {
            error=tr("Password is too short or does not match."); return false;
        }
    }
    if (op != "forget-password" && !consent(parent,selected+" — "+name)) { error=tr("System verification cancelled or unavailable."); return false; }
    QByteArray secret;
    QString pending;
    if (op == "bind") {
        for (int i=0;i<8;++i) secret += QByteArray::number(QRandomGenerator::system()->generate(),16).rightJustified(8,'0');
        value = QString::fromLatin1(secret);
        pending = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!vault(Vault::Write,key+"/"+pending,secret)) { error=tr("System credential storage unavailable."); return false; }
    } else if (op != "forget-password") {
        if (!vault(Vault::Read,key+"/"+prior,secret)) { error=tr("Use the account password to bind this device again."); return false; }
        proof = QString::fromLatin1(secret);
    }
    QJsonObject out;
    if (!send(uid,op,proof,value,out,error)) {
        if (!pending.isEmpty()) vault(Vault::Remove,key+"/"+pending,secret);
        return false;
    }
    if (pending.isEmpty()) settings.remove(key);
    else settings.setValue(key,pending);
    settings.sync();
    if (!prior.isEmpty()) vault(Vault::Remove,key+"/"+prior,secret);
    if (settings.status()!=QSettings::NoError) { error=tr("Could not save device settings."); return false; }
    return true;
}
bool renew(AccountData& data, QWidget* parent)
{
    if (busy || data.type!=AccountType::Yggdrasil || !data.yggdrasilConfig.managedLocal || !hasDesktop()) return false;
    QScopedValueRollback<bool> guard(busy,true);
    QString error;
    QJsonObject profile;
    if (!LocalYggdrasil::instance().profileInfo(data.profileId(),profile,error)) return false;
    const auto uid = profile.value("user_id").toString();
    const auto id = profile.value("id").toString();
    if (uid.isEmpty() || parseMinecraftUuid(id).isNull() || parseMinecraftUuid(id) != parseMinecraftUuid(data.profileId())) return false;
    const auto key = slot(uid);
    const auto binding = QSettings("LunaLauncher","TrustedDevices").value(key).toString();
    if (binding.isEmpty() || !consent(parent,tr("Sign in to %1").arg(profile.value("name").toString()))) return false;
    QByteArray secret;
    QJsonObject out;
    if (!vault(Vault::Read,key+"/"+binding,secret) || !send(uid,"login",QString::fromLatin1(secret),id,out,error)) return false;
    data.yggdrasilToken.token = out.value("accessToken").toString();
    data.yggdrasilToken.extra["clientToken"] = out.value("clientToken").toString();
    return true;
}
}
