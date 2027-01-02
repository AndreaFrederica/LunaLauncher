// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "minecraft/auth/AuthSession.h"
#include <QStringList>

QStringList authenticationArguments(const AuthSessionPtr& session);
