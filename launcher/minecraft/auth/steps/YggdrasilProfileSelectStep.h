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

#pragma once

#include <QJsonObject>
#include <QObject>

#include <functional>
#include <optional>

#include "minecraft/auth/AuthStep.h"
#include "minecraft/auth/steps/YggdrasilAuthStep.h"
#include "QObjectPtr.h"

/**
 * Step that handles profile selection when multiple profiles are available.
 * This step waits for the user to select a profile through a dialog.
 */
class YggdrasilProfileSelectStep : public AuthStep {
    Q_OBJECT

   public:
    explicit YggdrasilProfileSelectStep(AccountData* data);
    virtual ~YggdrasilProfileSelectStep() noexcept = default;

    void perform() override;
    void abort() override
    {
        if (m_bindTask) {
            disconnect(m_bindTask.get(), nullptr, this, nullptr);
            m_bindTask->abort();
            auto& token = m_data->type == AccountType::UnifiedPass ? m_data->unifiedPassToken : m_data->yggdrasilToken;
            token.extra.remove("pendingSelectedProfile");
        }
    }
    QString describe() override;

    void setSelectedProfile(const QString& profileId, const QString& profileName);
    void setSelector(std::function<std::optional<int>(const QJsonArray&)> selector) { m_selector = std::move(selector); }

   private:
    QVector<QJsonObject> m_availableProfiles;
    AuthStep::Ptr m_bindTask;
    std::function<std::optional<int>(const QJsonArray&)> m_selector;
};
