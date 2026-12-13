// SPDX-License-Identifier: MPL-2.0
#include "LauncherApiCore.h"
#include "LauncherApiSupport.h"
#include "Application.h"
#include "DataMigrationTask.h"
#include "settings/SettingsObject.h"
#include "ui/themes/ThemeManager.h"
#include <QCoreApplication>

namespace {
using ApiSchema::stringProperty;
using ApiSchema::boolProperty;
using ApiSchema::objectSchema;
using ApiResult::failure;
using ApiResult::success;
QString tr(const char* text) { return QCoreApplication::translate("OperationService", text); }

QJsonObject setDataLocation(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    if (!parameters.contains("portable")) return failure(tr("portable is required."), 2);
    const bool portable = parameters.value("portable").toBool();
    const bool copyData = parameters.value("copyData").toBool(false);
    QString error;
    if (copyData) {
        auto task = APPLICATION->createDataLocationTask(portable, &error);
        if (!task) return failure(error, 2);
        if (!ApiSupport::wait(api, task.get(), interaction, error)) return failure(error);
    }
    if (!APPLICATION->finishDataLocationSwitch(portable, &error)) return failure(error);
    return success(QJsonObject{ { "status", APPLICATION->dataLocationStatus() }, { "restartRequired", true }, { "copied", copyData } });
}

QJsonObject migrateStartupData(LauncherApi& api, const QJsonObject& parameters, UserInteraction& interaction)
{
    const auto name = parameters.value("name").toString().trimmed();
    const auto source = parameters.value("source").toString().trimmed();
    if (name.isEmpty() == source.isEmpty()) return failure(tr("Provide either a detected migration name or a custom source directory."), 2);
    QString error;
    auto task = APPLICATION->createDataMigrationTask(name, source, &error);
    if (!task) return failure(error, 2);
    if (!ApiSupport::wait(api, task.get(), interaction, error)) return failure(error);
    return success(QJsonObject{ { "migrated", source.isEmpty() ? name : source }, { "status", APPLICATION->startupStatus() } });
}

QJsonObject dismissStartupMigration(const QJsonObject& parameters)
{
    const auto name = parameters.value("name").toString().trimmed();
    if (name.isEmpty()) return failure(tr("A migration source name is required."), 2);
    QString error;
    if (!APPLICATION->declineDataMigration(name, &error)) return failure(error, 2);
    return success(QJsonObject{ { "dismissed", name }, { "status", APPLICATION->startupStatus() } });
}

QJsonObject completeStartupSetup()
{
    if (!APPLICATION->dataMigrationCandidates().isEmpty())
        return failure(tr("Complete or skip all pending data migrations first."), 2);
    // Do not mark setup complete while the stored Qt appearance points to a
    // removed managed package. The next launch must keep the wizard available
    // so the user can choose a valid Qt theme and icon theme here.
    auto* themeManager = APPLICATION->themeManager();
    if (!themeManager ||
        !themeManager->isValidApplicationTheme(APPLICATION->settings()->get("ApplicationTheme").toString()) ||
        !themeManager->isValidIconTheme(APPLICATION->settings()->get("IconTheme").toString()))
        return failure("Please choose a valid Qt application theme and icon theme before completing setup.", 2);
    APPLICATION->settings()->set("NeoUISetupComplete", true);
    return success(QJsonObject{ { "status", APPLICATION->startupStatus() } });
}

} // namespace

void registerLauncherApiStartup(LauncherApi& api)
{
    api.registerOperation({ "startup.status", "Read NeoUI first-run, migration, and setup state.", objectSchema({}) },
                          [](const QJsonObject&, UserInteraction&) { return ApiResult::success(APPLICATION->startupStatus()); });
    api.registerOperation({ "startup.data-location", "Read the current, portable, and system data directories.", objectSchema({}) },
                          [](const QJsonObject&, UserInteraction&) { return ApiResult::success(APPLICATION->dataLocationStatus()); });
    api.registerOperation({ "startup.set-data-location", "Switch the launcher between portable and system data profiles. Copying existing launcher data is optional.",
                        objectSchema({ { "portable", boolProperty("Use the portable UserData directory.") },
                                       { "copyData", boolProperty("Copy launcher settings and data before switching.") } },
                                     { "portable" }), {}, true },
                          [&api](const QJsonObject& p, UserInteraction& ui) { return setDataLocation(api, p, ui); });
    api.registerOperation({ "startup.migrate", "Copy a detected or user-selected Prism/PolyMC/MultiMC data directory.",
                        objectSchema({ { "name", stringProperty("Migration source name returned by startup.status.") },
                                       { "source", stringProperty("Absolute path to a custom launcher data directory.") } }) },
                          [&api](const QJsonObject& p, UserInteraction& ui) { return migrateStartupData(api, p, ui); });
    api.registerOperation({ "startup.dismiss-migration", "Remember that a detected legacy data directory should not be migrated.",
                        objectSchema({ { "name", stringProperty("Migration source name returned by startup.status.") } }, { "name" }) },
                          [](const QJsonObject& p, UserInteraction&) { return dismissStartupMigration(p); });
    api.registerOperation({ "startup.complete", "Persist that the NeoUI first-run setup has been completed.", objectSchema({}) },
                          [](const QJsonObject&, UserInteraction&) { return completeStartupSetup(); });
}
