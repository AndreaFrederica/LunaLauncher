// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Luna Launcher - Minecraft Launcher
 *  Copyright (C) 2025 AndreaFrederica <andreafrederica@outlook.com>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "YggdrasilProfileSelectStep.h"
#include "UnifiedPassAuthStep.h"
#include "minecraft/auth/MinecraftUuid.h"

#include "ui/dialogs/YggdrasilProfileSelectDialog.h"

#include <QJsonArray>
#include <QPointer>
#include <QVariantMap>

YggdrasilProfileSelectStep::YggdrasilProfileSelectStep(AccountData* data) : AuthStep(data) {}

QString YggdrasilProfileSelectStep::describe()
{
    return tr("Selecting Yggdrasil profile");
}

void YggdrasilProfileSelectStep::perform()
{
    // If the profile was already set by the authentication step (server returned selectedProfile),
    // we can skip this step
    if (!m_data->minecraftProfile.id.isEmpty()) {
        emit finished(AccountTaskState::STATE_WORKING, tr("Profile already selected"));
        return;
    }

    QVariantMap* tokenExtra = m_data->type == AccountType::UnifiedPass ? &m_data->unifiedPassToken.extra
                                                                          : &m_data->yggdrasilToken.extra;

    // Extract available profiles from token extra data
    auto availableProfilesVar = tokenExtra->value("availableProfiles");
    if (availableProfilesVar.isNull() || !availableProfilesVar.canConvert<QJsonArray>()) {
        // No profiles to select from, profile should have been set by auth step
        if (!m_data->minecraftProfile.id.isEmpty()) {
            emit finished(AccountTaskState::STATE_WORKING, tr("Profile already selected"));
        } else {
            emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("No profiles available for this account"));
        }
        return;
    }

    const QJsonArray profilesArray = availableProfilesVar.toJsonArray();
    QJsonArray validProfilesArray;
    for (const auto& profileValue : profilesArray) {
        if (!profileValue.isObject())
            continue;
        const auto profile = profileValue.toObject();
        if (parseMinecraftUuid(profile.value("id").toString()).isNull() || profile.value("name").toString().trimmed().isEmpty())
            continue;
        m_availableProfiles.append(profile);
        validProfilesArray.append(profile);
    }

    if (m_availableProfiles.isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("No profiles available for this account"));
        return;
    }

    // If only one profile, automatically select it
    if (m_availableProfiles.size() == 1) {
        auto profileObj = m_availableProfiles.first();
        QString profileId = profileObj.value("id").toString();
        QString profileName = profileObj.value("name").toString();
        setSelectedProfile(profileId, profileName);
        return;
    }

    if (m_selector) {
        const auto selected = m_selector(validProfilesArray);
        if (selected && *selected >= 0 && *selected < m_availableProfiles.size()) {
            const auto profile = m_availableProfiles.at(*selected);
            setSelectedProfile(profile.value("id").toString(), profile.value("name").toString());
        } else {
            emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Profile selection cancelled"));
        }
        return;
    }

    // Multiple profiles - show dialog
    QPointer<YggdrasilProfileSelectDialog> dialog = new YggdrasilProfileSelectDialog(m_availableProfiles);
    int result = dialog->exec();
    if (result == QDialog::Accepted && dialog) {
        SelectedProfile profile = dialog->selectedProfile();
        setSelectedProfile(profile.id, profile.name);
    } else {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Profile selection cancelled"));
    }
    delete dialog;
}

void YggdrasilProfileSelectStep::setSelectedProfile(const QString& profileId, const QString& profileName)
{
    if (parseMinecraftUuid(profileId).isNull() || profileName.trimmed().isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("The selected profile is invalid"));
        return;
    }

    // Selection must bind the server token too; only updating launcher fields
    // leaves a multi-profile access token unusable for session authentication.
    const bool unified = m_data->type == AccountType::UnifiedPass;
    if ((unified || m_data->yggdrasilConfig.tokenType == YggdrasilTokenType::Standard) && m_data->minecraftProfile.id.isEmpty()) {
        auto& token = unified ? m_data->unifiedPassToken : m_data->yggdrasilToken;
        token.extra["pendingSelectedProfile"] = QJsonObject{{"id", profileId}, {"name", profileName}};
        if (unified)
            m_bindTask = makeShared<UnifiedPassAuthStep>(m_data, UnifiedPassAuthStep::RequestType::Refresh);
        else
            m_bindTask = makeShared<YggdrasilAuthStep>(m_data, YggdrasilAuthStep::RequestType::Refresh);
        connect(m_bindTask.get(), &AuthStep::finished, this, [this, profileId, unified](AccountTaskState state, const QString& message) {
            (unified ? m_data->unifiedPassToken : m_data->yggdrasilToken).extra.remove("pendingSelectedProfile");
            if (state != AccountTaskState::STATE_WORKING || m_data->minecraftProfile.id != profileId) {
                emit finished(AccountTaskState::STATE_FAILED_SOFT, message);
                return;
            }
            setSelectedProfile(profileId, m_data->minecraftProfile.name);
        });
        m_bindTask->perform();
        return;
    }
    m_data->minecraftProfile.id = profileId;
    m_data->minecraftProfile.name = profileName;
    m_data->minecraftProfile.validity = Validity::Certain;

    if (m_data->type == AccountType::UnifiedPass) {
        m_data->unifiedPassToken.extra.remove("credentials");
        m_data->unifiedPassToken.extra.remove("username");
        m_data->unifiedPassToken.extra.remove("availableProfiles");
    } else {
        if (m_data->yggdrasilConfig.littleSkinConnect) {
            m_data->yggdrasilToken.extra.remove("credentials");
            m_data->yggdrasilToken.extra.remove("username");
        }
        const bool hasRefreshToken = !m_data->yggdrasilToken.extra.value("refreshToken").toString().isEmpty();
        const bool isOAuthWithoutRefresh = m_data->yggdrasilConfig.tokenType == YggdrasilTokenType::OAuth && !hasRefreshToken;
        if (!isOAuthWithoutRefresh)
            m_data->yggdrasilToken.extra.remove("credentials");
        m_data->yggdrasilToken.extra.remove("availableProfiles");
    }

    emit finished(AccountTaskState::STATE_WORKING, tr("Profile selected: %1").arg(profileName));
}
