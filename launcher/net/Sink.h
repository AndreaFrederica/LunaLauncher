// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2022 flowln <flowlnlnln@gmail.com>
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
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#pragma once

#include <QIODevice>
#include <QNetworkReply>

#include "Validator.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace Net {
class Sink {
   public:
    enum class InitType : std::uint8_t { Ok, CacheHit };
    using InitResult = Result<InitType>;

    Sink() = default;
    virtual ~Sink() = default;

   public:
    virtual auto init(QNetworkRequest& request) -> InitResult = 0;
    virtual auto write(const QByteArray& data) -> ::Result<> = 0;
    virtual auto abort() -> void = 0;
    virtual auto finalize(QNetworkReply& reply) -> ::Result<> = 0;

    virtual auto hasLocalData() -> bool = 0;

    void setExpectedSize(qint64 bytes) { m_expectedSize = bytes; }
    bool hasValidators() const { return m_expectedSize >= 0 || !validators.empty(); }

    Result<> validateExternalData(QIODevice& input)
    {
        initAllValidators();
        QByteArray chunk(256 * 1024, Qt::Uninitialized);
        while (true) {
            const auto count = input.read(chunk.data(), chunk.size());
            if (count < 0 || (!count && !input.atEnd())) {
                failAllValidators();
                return std::unexpected(input.errorString());
            }
            if (!count)
                break;
            const auto data = QByteArray::fromRawData(chunk.constData(), count);
            writeAllValidators(data);
        }
        auto result = finalizeAllValidators();
        if (!result)
            failAllValidators();
        return result;
    }

    void addValidator(Validator* validator)
    {
        if (validator) {
            validators.push_back(std::shared_ptr<Validator>(validator));
        }
    }

   protected:
    void initAllValidators()
    {
        m_receivedSize = 0;
        for (auto& validator : validators)
            validator->init();
    }
    Result<> finalizeAllValidators()
    {
        if (m_expectedSize >= 0 && m_receivedSize != m_expectedSize)
            return std::unexpected(QStringLiteral("File size mismatch: expected %1 bytes, got %2")
                                       .arg(m_expectedSize).arg(m_receivedSize));
        for (auto& validator : validators) {
            TRY(validator->validate());
        }
        return {};
    }
    void failAllValidators()
    {
        for (auto& validator : validators)
            validator->abort();
    }
    void writeAllValidators(const QByteArray& data)
    {
        m_receivedSize += data.size();
        for (auto& validator : validators)
            validator->write(data);
    }

   protected:
    std::vector<std::shared_ptr<Validator>> validators;

   private:
    qint64 m_expectedSize = -1;
    qint64 m_receivedSize = 0;
};
}  // namespace Net
