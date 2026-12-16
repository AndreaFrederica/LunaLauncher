// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QObject>
#include <functional>

struct AccountData;
class QWidget;
namespace LocalIdentity {
bool manage(QWidget*, const QString&, QString&);
bool renew(AccountData&, QWidget*);
// Local consent alone never grants a server session or a password reset.
enum class Result { Verified, Cancelled, Unavailable, Denied };
using Completion = std::function<void(Result)>;
void verify(QObject* context, quintptr parentWindow, const QString& reason, Completion completion);
}
