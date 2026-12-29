// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QVariant>

// Pass through registerSetting when computing a default requires disk I/O.
// The provider owns its caching policy. Stored values bypass it entirely.
struct DeferredDefault {
    QVariant (*resolve)();
};
