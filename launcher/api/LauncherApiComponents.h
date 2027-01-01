/* SPDX-License-Identifier: MPL-2.0 */

#pragma once

#include <QString>

class LauncherApi;
class MinecraftInstance;
class UserInteraction;

namespace ApiComponents {
/** Resolve cached component metadata before inspecting the effective profile. */
bool ensureLoaded(MinecraftInstance* instance, LauncherApi& api, UserInteraction& interaction, QString* error);
}

/** Register the component/profile operations used by alternate launcher UIs. */
void registerLauncherApiComponentOperations(LauncherApi& api);
