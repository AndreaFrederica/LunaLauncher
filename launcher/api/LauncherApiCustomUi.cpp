// SPDX-License-Identifier: GPL-3.0-only

#include "LauncherApiCustomUi.h"

#include <QJsonObject>
#include <QString>

#include "Application.h"
#include "BaseInstance.h"
#include "InstanceList.h"
#include "CustomUiRuntime.h"
#include "cli/OperationService.h"
#include "minecraft/MinecraftInstance.h"

namespace {

MinecraftInstance* findMinecraftInstance(const QString& reference)
{
    auto list = APPLICATION->instances();
    auto instance = list->getInstanceById(reference);
    if (!instance) instance = list->getInstanceByManagedName(reference);
    if (!instance) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->at(i)->name().compare(reference, Qt::CaseInsensitive) == 0) {
                instance = list->at(i);
                break;
            }
        }
    }
    return dynamic_cast<MinecraftInstance*>(instance);
}

}  // namespace

QJsonObject runInstanceCustomUiOperation(const QString& action, const QJsonObject& parameters)
{
    const auto reference = parameters.value("instance").toString();
    if (reference.isEmpty()) return OperationService::failure("parameters.instance is required.", 2);
    auto* target = findMinecraftInstance(reference);
    if (!target) return OperationService::failure("The Minecraft instance does not exist.", 2);
    if (action == "trigger" && !parameters.value("control").isObject())
        return OperationService::failure("control must be an object.", 2);

    const bool keybindings = action == "keybindings" || action == "set-keybinding";
    CustomUiRuntime runtime(target, keybindings);
    const bool loaded = runtime.load();
    if (action == "set-keybinding") {
        const auto id = parameters.value("id").toString();
        const auto tabs = runtime.snapshot().value("tabs").toArray();
        for (const auto& tab : tabs) {
            const auto controls = tab.toObject().value("controls").toArray();
            for (const auto& item : controls) {
                const auto control = item.toObject();
                if (id.isEmpty() || control.value("id").toString() != id) continue;
                const bool triggered = runtime.trigger(control, parameters.value("value"));
                auto result = runtime.snapshot();
                result["triggered"] = triggered;
                return OperationService::success(result);
            }
        }
        return OperationService::failure(QObject::tr("Key bindings changed. Refresh the list and try again."), 2);
    }
    if (action == "trigger") {
        const bool triggered = runtime.trigger(parameters.value("control").toObject(), parameters.value("value"));
        auto result = runtime.snapshot();
        result["triggered"] = triggered;
        return OperationService::success(result);
    }
    if (action == "save") {
        const bool saved = runtime.persist();
        auto result = runtime.snapshot();
        result["saved"] = saved;
        return OperationService::success(result);
    }
    auto result = runtime.snapshot();
    result["loaded"] = loaded;
    return OperationService::success(result);
}
