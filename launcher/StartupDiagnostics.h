#pragma once

#include <QtCore/qglobal.h>

namespace StartupDiagnostics {
inline bool enabled()
{
    static const bool active = qEnvironmentVariableIntValue("LUNA_STARTUP_DIAGNOSTICS") == 1;
    return active;
}
}  // namespace StartupDiagnostics
