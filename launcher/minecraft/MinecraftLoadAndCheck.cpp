#include "MinecraftLoadAndCheck.h"
#include "Application.h"
#include "Component.h"
#include "MinecraftInstance.h"
#include "meta/VersionList.h"
#include "PackProfile.h"

MinecraftLoadAndCheck::MinecraftLoadAndCheck(MinecraftInstance* inst, Net::Mode netmode) : m_inst(inst), m_netmode(netmode) {}

void MinecraftLoadAndCheck::executeTask()
{
    auto profile = m_inst->getPackProfile();
    if (m_netmode != Net::Mode::Online || !m_inst->settings()->get("UseLatestMinecraftVersion").toBool()) {
        reloadProfile();
        return;
    }

    // A headless update may be the first consumer of this instance's component list.
    if (auto result = profile->ensureLoaded(); !result) {
        emitFailed(result.error);
        return;
    }
    auto game = profile->getComponent("net.minecraft");
    auto versions = game && !game->isCustom() && !game->isForeignFile() ? game->getVersionList() : nullptr;
    if (!versions || !(m_task = versions->getLoadTask())) {
        reloadProfile();
        return;
    }
    const auto original = game->getVersion();
    connect(m_task.get(), &Task::aborted, this, &MinecraftLoadAndCheck::emitAborted);
    connect(m_task.get(), &Task::failed, this, [this](const QString& reason) {
        logWarning(tr("Could not check for a newer Minecraft version: %1").arg(reason));
        reloadProfile();
    });
    connect(m_task.get(), &Task::succeeded, this, [this, versions, original] {
        auto profile = m_inst->getPackProfile();
        auto game = profile->getComponent("net.minecraft");
        auto* settings = m_inst->settings();
        const auto latest = versions->getLatest(settings->get("UseLatestMinecraftVersionType").toString() != "any");
        if (latest && game && !game->isCustom() && !game->isForeignFile() && game->getVersion() == original &&
            latest->descriptor() != original && settings->get("UseLatestMinecraftVersion").toBool() &&
            profile->setComponentVersion("net.minecraft", latest->descriptor(), true)) {
            profile->saveNow();
            if (APPLICATION->settings()->get("AutomaticJavaSwitch").toBool() && settings->get("AutomaticJava").toBool() &&
                settings->get("OverrideJavaLocation").toBool()) {
                settings->set("OverrideJavaLocation", false);
            }
        }
        reloadProfile();
    });
    propagateFromOther(m_task.get());
    auto task = m_task;
    task->start();
}

void MinecraftLoadAndCheck::reloadProfile()
{
    if (m_task)
        disconnect(m_task.get(), nullptr, this, nullptr);
    auto components = m_inst->getPackProfile();
    if (auto result = components->reload(m_netmode); !result) {
        emitFailed(result.error);
        return;
    }
    m_task = components->getCurrentTask();

    if (!m_task) {
        emitSucceeded();
        return;
    }
    connect(m_task.get(), &Task::succeeded, this, &MinecraftLoadAndCheck::emitSucceeded);
    connect(m_task.get(), &Task::failed, this, &MinecraftLoadAndCheck::emitFailed);
    connect(m_task.get(), &Task::aborted, this, &MinecraftLoadAndCheck::emitAborted);
    propagateFromOther(m_task.get());
}

bool MinecraftLoadAndCheck::canAbort() const
{
    if (m_task) {
        return m_task->canAbort();
    }
    return true;
}

bool MinecraftLoadAndCheck::abort()
{
    if (m_task && m_task->canAbort()) {
        return m_task->abort();
    }
    return Task::abort();
}
