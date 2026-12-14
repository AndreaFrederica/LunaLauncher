// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QJsonArray>
#include "minecraft/auth/AccountData.h"
#include "minecraft/auth/MinecraftUuid.h"

namespace YggdrasilResponse {
inline bool validProfile(const QJsonObject& profile)
{
    return !parseMinecraftUuid(profile.value("id").toString()).isNull() && !profile.value("name").toString().trimmed().isEmpty();
}

// Check the entire reply before replacing a previously usable account.
inline bool apply(const QJsonObject& obj, Token& token, MinecraftProfile& profile, bool refresh)
{
    const auto access = obj.value("accessToken").toString();
    const auto previous = token.extra.value("clientToken").toString();
    const auto client = obj.value("clientToken").toString();
    if (access.trimmed().isEmpty() || client.trimmed().isEmpty() || (!previous.isEmpty() && client != previous))
        return false;
    const auto selected = obj.value("selectedProfile");
    const auto current = selected.toObject();
    const bool choose = selected.isUndefined() || selected.isNull();
    QJsonArray choices;
    if (choose) {
        if (refresh)
            return false;
        for (const auto& candidate : obj.value("availableProfiles").toArray()) {
            if (validProfile(candidate.toObject()))
                choices.append(candidate);
        }
        if (choices.isEmpty())
            return false;
    } else if (!validProfile(current)) {
        return false;
    }
    const auto expected = token.extra.value("pendingSelectedProfile").toJsonObject().value("id").toString(profile.id);
    if (refresh && parseMinecraftUuid(expected) != parseMinecraftUuid(current.value("id").toString()))
        return false;
    token.issueInstant = QDateTime::currentDateTimeUtc();
    token.notAfter = {};
    token.token = access;
    token.validity = Validity::Certain;
    token.extra["clientToken"] = client;
    token.extra.remove("credentials");
    token.extra.remove("availableProfiles");
    const auto user = obj.value("user").toObject();
    if (!user.isEmpty()) {
        token.extra["userId"] = user.value("id").toString();
        token.extra["userName"] = user.value("username").toString();
    }
    if (choose) {
        profile = {};
        token.extra["availableProfiles"] = choices;
    } else {
        profile.id = refresh ? expected : current.value("id").toString();
        profile.name = current.value("name").toString();
        profile.validity = Validity::Certain;
    }
    return true;
}
}  // namespace YggdrasilResponse
