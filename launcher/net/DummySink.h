// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (c) 2025 Octol1ttle <l1ttleofficial@outlook.com>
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

#include "Sink.h"

namespace Net {

class DummySink : public Sink {
   public:
    explicit DummySink() {}
    ~DummySink() override {}
    auto init(QNetworkRequest& request) -> InitResult override { return InitType::Ok; }
    auto write(const QByteArray& data) -> ::Result<> override { return {}; }
    auto abort() -> void override { }
    auto finalize(QNetworkReply& reply) -> ::Result<> override { return {}; }
    auto hasLocalData() -> bool override { return false; }
};

}  // namespace Net
