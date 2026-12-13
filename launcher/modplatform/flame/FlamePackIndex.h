//
// Created by timoreo on 16/01/2022.
//

#pragma once

#include <QJsonObject>
#include "Result.h"
#include "modplatform/ModIndex.h"

namespace Flame::Parse {
[[nodiscard]] Result<> loadIndexedPack(ModPlatform::IndexedPack& pack, const QJsonObject& obj);
}  // namespace Flame::Parse
