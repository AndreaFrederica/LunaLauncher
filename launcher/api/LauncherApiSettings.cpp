// SPDX-License-Identifier: MPL-2.0

#include "api/LauncherApiCore.h"
#include "api/LauncherApi.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QSet>
#include <QVariant>

#include "Application.h"
#include "BaseInstance.h"
#include "api/ApiTypes.h"
#include "api/LauncherApiObjects.h"
#include "api/LauncherApiSupport.h"
#include "cli/UserInteraction.h"
#include "net/Aria2Manager.h"
#include "net/NetJob.h"
#include "net/LunaDownloadLibrary.h"
#include "settings/Setting.h"
#include "settings/SettingsObject.h"

namespace {
bool isSensitiveSetting(const QString& id)
{
    const auto lower = id.toLower();
    return lower.endsWith("password") || lower.endsWith("proxypass") || lower.contains("token") || lower.contains("secret") ||
           lower.endsWith("keyoverride");
}

void applyRuntimeDownloadSettings(const QString& key)
{
    if (!APPLICATION_DYN)
        return;

    const auto settings = APPLICATION->settings();
    if (key == "LunaDownloadThreadLimit") {
        auto& library = LunaDownloadLibrary::instance();
        if (library.isLoaded())
            library.setThreadLimit(qMax(1, settings->get(key).toInt()));
    } else if (key == "LunaDownloadChunkLimit") {
        auto& library = LunaDownloadLibrary::instance();
        if (library.isLoaded()) library.setChunkLimit(settings->get(key).toInt());
    } else if (key == "LunaDownloadSmartConcurrency") {
        auto& library = LunaDownloadLibrary::instance();
        if (library.isLoaded())
            library.setSmartConcurrency(settings->get(key).toBool());
    } else if (key == "LunaDownloadSpeedLimitKBps") {
        auto& library = LunaDownloadLibrary::instance();
        if (library.isLoaded())
            library.setSpeedLimit(static_cast<qint64>(qMax(0, settings->get(key).toInt())) * 1024);
    }

    if (key == "NumberOfConcurrentDownloads")
        NetJob::applyRuntimeSettings();

    if (key == "Aria2MaxConcurrentDownloads" || key == "NumberOfConcurrentDownloads" ||
        key == "Aria2FollowLauncherDownloadLimits" || key == "Aria2PollInterval") {
        Net::Aria2Manager::instance()->applyRuntimeSettings();
    }

    if (key == "ProxyType" || key == "ProxyAddr" || key == "ProxyPort" || key == "ProxyUser" || key == "ProxyPass") {
        APPLICATION->updateProxySettings(settings->get("ProxyType").toString(), settings->get("ProxyAddr").toString(),
                                         settings->get("ProxyPort").toInt(), settings->get("ProxyUser").toString(),
                                         settings->get("ProxyPass").toString());
    }
}

QString settingCategory(const QString& id)
{
    // Keep this list limited to values that are consumed exclusively by the
    // legacy Qt widgets. Settings which affect launching, downloads, or the
    // launcher service stay in a shared category so alternative UIs can use
    // them through the API.
    static const QSet<QString> qtOnly{
        "IconTheme", "ApplicationTheme", "BackgroundCat", "ThemeDownloadSources", "ThemeDownloadSource",
        "LastUsedGroupForNewInstance", "MenuBarInsteadOfToolBar", "UseNewUI", "InstanceToolbarFixedWidth", "ShowNewsBar", "StatusBarVisible",
        "ShowServerPreview",
        "ServerPreviewDynamicWidth", "ShowTerracottaToolBar", "ShowYukariConnectToolBar", "ShowTerracottaStatusBar",
        "ShowYukariConnectStatusBar", "ConsoleFont", "ConsoleFontSize", "ConsoleColorScheme", "JsonEditor",
        "Language", "UseSystemLocale", "TheCat", "CatOpacity", "CatFit", "ToolbarsLocked", "InstSortMode",
        "InstRenamingMode", "SelectedInstance", "MainWindowState", "MainWindowGeometry", "ConsoleWindowState",
        "ConsoleWindowGeometry", "SettingsGeometry", "PagedGeometry", "NewInstanceGeometry", "UpdateDialogGeometry",
        "NewsGeometry", "ModDownloadGeometry", "RPDownloadGeometry", "TPDownloadGeometry", "ShaderDownloadGeometry",
        "DataPackDownloadGeometry", "WorldManagementGeometry"
    };
    static const QSet<QString> paths{
        "InstanceDir", "CentralModsDir", "IconsDir", "DownloadsDir", "SkinsDir", "JavaDir", "GlobalDataPacksPath",
        "JavaPath", "CustomGLFWPath", "CustomOpenALPath", "CustomSDLPath", "Aria2ExecutablePath", "CurseForgeExternalToolPath",
        "FTBAppInstancesPath", "InstanceDirBookmark", "CentralModsDirBookmark", "IconsDirBookmark",
        "DownloadsDirBookmark", "SkinsDirBookmark", "JavaDirBookmark"
    };
    static const QSet<QString> network{
        "ProxyType", "ProxyAddr", "ProxyPort", "ProxyUser", "ProxyPass", "RequestTimeout", "UserAgentOverride",
        "Aria2ProxyType", "Aria2ProxyAddr", "Aria2ProxyPort", "Aria2ProxyUser", "Aria2ProxyPass"
    };
    static const QSet<QString> downloads{
        "NumberOfConcurrentTasks", "FileOperationThreadLimit", "KeepImportedClientFilename", "NumberOfConcurrentDownloads", "NetworkRetryLimit", "NumberOfManualRetries", "AssetCacheExpiryDays",
        "DownloadsDirWatchRecursive", "MoveModsFromDownloadsDir", "ModMetadataDisabled", "ModDependenciesDisabled", "McModSearchEnabled",
        "SkipModpackUpdatePrompt", "GlobalDataPacksEnabled", "ModDownloadLoaders", "OverrideModDownloadLoaders",
        "AssetVerificationMode", "DownloadBackend", "DownloadDiagnostics", "ShowDownloadEngine", "OverwriteForgeUid", "LunaDownloadFallbackToQt", "LunaDownloadThreadLimit", "LunaDownloadChunkLimit", "CacheDownloadArtifacts",
        "LunaDownloadSpeedLimitKBps", "LunaDownloadSlowKiB", "LunaDownloadSmartConcurrency", "SharedResourceLibrary", "LunaDownloadSkipRangeProbe", "LunaDownloadSingleSmallFiles", "LunaDownloadSlowTakeover", "LibraryDownloadPatchesEnabled", "Aria2Enabled", "Aria2AutoInstall", "Aria2FallbackToQt",
        "Aria2FollowLauncherDownloadLimits", "Aria2MaxConcurrentDownloads", "Aria2MaxConnectionPerServer",
        "Aria2Split", "Aria2MinSplitSize", "Aria2FileAllocation", "Aria2Continue", "Aria2RpcPort",
        "Aria2PollInterval", "Aria2ExtraArgs", "Aria2UseLauncherProxy", "CurseForgeDownloadBrowser",
        "ShowModIncompat", "FallbackMRBlockedMods", "CurseForgeModrinthFallback", "MetaURLOverride", "LocalServiceCache", "ResourceURLOverride", "DownloadMirrorType",
        "ModrinthMirror", "CurseForgeMirror", "ModrinthMirrorURL", "CurseForgeMirrorURL", "LibrariesURL", "LegacyFMLLibsURLOverride", "MojangDownloadsMirrorURL",
        "ModrinthDownloadMirrorURL",
        "CFKeyOverride", "FlameKeyOverride", "ModrinthToken"
    };
    static const QSet<QString> java{
        "OverrideJavaLocation", "IgnoreJavaCompatibility", "JvmArgs", "IgnoreJavaWizard", "AutomaticJavaSwitch",
        "AutomaticJavaDownload", "PermGen", "LowMemWarning", "MinMemAlloc", "MaxMemAlloc", "JavaSignature",
        "JavaArchitecture", "JavaRealArchitecture", "JavaVersion", "JavaVendor", "LastHostname",
        "UserAskedAboutAutomaticJavaDownload", "PinnedJavaPaths"
    };
    static const QSet<QString> launch{
        "LaunchMaximized", "MinecraftWinWidth", "MinecraftWinHeight", "CloseAfterLaunch", "QuitAfterGameStop",
        "UseLatestMinecraftVersion", "UseLatestMinecraftVersionType",
        "JoinServerOnLaunch", "JoinServerOnLaunchAddress", "JoinWorldOnLaunch", "InstanceAccountId",
        "TemplateDir", "DownloadGameFilesDuringInstanceCreation", "EditInstanceOnDoubleClick", "EnableCat", "WorldTools",
        "PreLoadCommand", "PreLaunchCommand", "WrapperCommand", "PostExitCommand", "Env", "LastOfflinePlayerName", "MSAClientIDOverride",
        "JProfilerPath", "JVisualVMPath", "MCEditPath", "Profiler"
    };
    static const QSet<QString> console{
        "ShowConsole", "AutoCloseConsole", "ShowConsoleOnError", "LogPrePostOutput", "ConsoleMaxLines", "ConsoleOverflowStop"
    };
    static const QSet<QString> compatibility{
        "OnlineFixes", "UseNativeGLFW", "UseNativeOpenAL", "UseNativeSDL", "EnableFeralGamemode", "EnableMangoHud", "UseDiscreteGpu", "RecommendDiscreteGpu",
        "UseZink", "OverrideLegacySettings"
    };
    static const QSet<QString> time{ "ShowGameTime", "RecordGameTime", "ShowGlobalGameTime", "ShowGameTimeWithoutDays" };
    static const QSet<QString> instance{
        "name", "iconKey", "notes", "WindowTitle", "InstanceType", "linkedInstances", "shortcuts", "ManagedPack",
        "ManagedPackType", "ManagedPackID", "ManagedPackName", "ManagedPackVersionID", "ManagedPackVersionName",
        "ManagedPackURL", "lastLaunchTime", "totalTimePlayed", "lastTimePlayed", "AutomaticJava"
    };
    static const QSet<QString> instanceOverrides{
        "OverrideJava", "OverrideJavaLocation", "OverrideWindowTitle", "OverrideGameTime", "OverrideCommands",
        "OverrideLaunchCmd", "OverrideConsole"
    };
    if (qtOnly.contains(id)) return "qt-ui";
    if (instance.contains(id)) return "instance";
    if (instanceOverrides.contains(id) || id.startsWith("Override")) return "instance-overrides";
    if (paths.contains(id)) return "paths";
    if (network.contains(id)) return "network";
    if (downloads.contains(id)) return "downloads";
    if (java.contains(id)) return "java";
    if (console.contains(id)) return "console";
    if (launch.contains(id)) return "launch";
    if (compatibility.contains(id)) return "compatibility";
    if (time.contains(id)) return "playtime";
    return "advanced";
}

QString settingSurface(const QString& id)
{
    return settingCategory(id) == "qt-ui" ? QStringLiteral("qt") : QStringLiteral("shared");
}

QJsonValue variantToJson(const QVariant& value)
{
    if (!value.isValid() || value.isNull())
        return QJsonValue::Null;
    if (value.metaType().flags().testFlag(QMetaType::IsEnumeration))
        return value.toInt();
    if (value.metaType().id() == QMetaType::QByteArray)
        return QString::fromLatin1(value.toByteArray().toBase64());
    const auto converted = QJsonValue::fromVariant(value);
    return converted.isUndefined() ? QJsonValue(value.toString()) : converted;
}

QString variantTypeName(const QVariant& value, const QVariant& fallback)
{
    const auto type = value.isValid() ? value.metaType() : fallback.metaType();
    return type.isValid() && type.name() ? QString::fromLatin1(type.name()) : QStringLiteral("QVariant");
}

bool isBooleanApiSetting(const QString& key)
{
    static const QSet<QString> keys{ "LunaDownloadSmartConcurrency", "SharedResourceLibrary", "LunaDownloadSkipRangeProbe", "LunaDownloadSingleSmallFiles", "LunaDownloadSlowTakeover", "LibraryDownloadPatchesEnabled", "CacheDownloadArtifacts",
                                     "AutomaticJavaSwitch", "AutomaticJavaDownload", "AutomaticJava", "OverrideJavaLocation",
                                     "IgnoreJavaCompatibility", "IgnoreJavaWizard" };
    return keys.contains(key);
}

QVariant settingTypeReference(const std::shared_ptr<Setting>& setting, const QVariant& current)
{
    if (setting && isBooleanApiSetting(setting->id()))
        return QVariant(false);
    // Prefer the registered default value's type over the current value because
    // INI persistence reloads saved booleans and numbers as QString.
    if (setting && setting->defValue().isValid())
        return setting->defValue();
    return current;
}

QVariant normalizeSettingVariant(QVariant value, const QVariant& defaultValue, const QString& key)
{
    // INI persistence returns strings for saved settings. Normalize back to the
    // registered schema type so API callers receive booleans and numbers rather
    // than stringified values (which breaks JS truthiness and strict equality).
    if (isBooleanApiSetting(key) || defaultValue.metaType().id() == QMetaType::Bool)
        return value.toBool();
    if (!value.isValid() || !defaultValue.isValid())
        return value;

    const auto targetType = defaultValue.metaType();
    if (value.metaType() == targetType)
        return value;

    if (targetType.flags().testFlag(QMetaType::IsEnumeration)) {
        bool ok = false;
        const int intVal = value.toInt(&ok);
        return ok ? QVariant(intVal) : value;
    }

    switch (targetType.id()) {
        case QMetaType::Int:
        case QMetaType::UInt:
        case QMetaType::LongLong:
        case QMetaType::ULongLong:
        case QMetaType::Double:
        case QMetaType::Float: {
            QVariant converted = value;
            if (converted.convert(targetType))
                return converted;
            break;
        }
        default:
            break;
    }
    return value;
}

QJsonObject describeSetting(SettingsObject* settings, const std::shared_ptr<Setting>& setting, bool reveal)
{
    auto defaultValue = setting->defValue();
    if (isBooleanApiSetting(setting->id()))
        defaultValue = defaultValue.toBool();
    auto value = normalizeSettingVariant(settings->get(setting->id()), defaultValue, setting->id());
    const bool sensitive = isSensitiveSetting(setting->id());
    const bool redacted = sensitive && !reveal;
    return { { "key", setting->id() },
             { "type", variantTypeName(value, defaultValue) },
             { "value", redacted ? QJsonValue(QStringLiteral("***")) : variantToJson(value) },
             { "default", redacted ? QJsonValue(QStringLiteral("***")) : variantToJson(defaultValue) },
             { "isDefault", value == defaultValue },
             { "sensitive", sensitive },
             { "redacted", redacted },
             { "category", settingCategory(setting->id()) },
             { "surface", settingSurface(setting->id()) } };
}

bool convertSettingValue(const QJsonValue& input, const QVariant& reference, QVariant* output, QString* error)
{
    if (!reference.isValid()) {
        *output = input.toVariant();
        return true;
    }

    const auto type = reference.metaType();
    const auto fail = [error, type] {
        if (error)
            *error = QObject::tr("The value cannot be converted to %1.").arg(QString::fromLatin1(type.name()));
        return false;
    };

    if (type.id() == QMetaType::QString) {
        if (input.isString()) {
            *output = input.toString();
        } else if (input.isBool()) {
            *output = input.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        } else if (input.isDouble()) {
            *output = QString::number(input.toDouble(), 'g', 16);
        } else {
            return fail();
        }
        return true;
    }
    if (type.id() == QMetaType::Bool) {
        if (input.isBool()) {
            *output = input.toBool();
            return true;
        }
        if (input.isDouble() && (input.toDouble() == 0 || input.toDouble() == 1)) {
            *output = input.toDouble() == 1;
            return true;
        }
        const auto text = input.toString().trimmed().toLower();
        if (text == "true" || text == "yes" || text == "on" || text == "1") {
            *output = true;
            return true;
        }
        if (text == "false" || text == "no" || text == "off" || text == "0") {
            *output = false;
            return true;
        }
        return fail();
    }
    if (type.id() == QMetaType::QStringList) {
        if (!input.isArray())
            return fail();
        QStringList values;
        for (const auto& item : input.toArray()) {
            if (!item.isString())
                return fail();
            values.append(item.toString());
        }
        *output = values;
        return true;
    }
    if (type.id() == QMetaType::QByteArray) {
        if (!input.isString())
            return fail();
        *output = QByteArray::fromBase64(input.toString().toLatin1());
        return true;
    }

    QVariant converted = input.toVariant();
    if (type.flags().testFlag(QMetaType::IsEnumeration)) {
        bool ok = input.isDouble();
        const auto value = input.isDouble() ? static_cast<int>(input.toDouble()) : input.toString().toInt(&ok);
        if (!ok)
            return fail();
        converted = value;
    }
    if (!converted.convert(type))
        return fail();
    *output = converted;
    return true;
}

SettingsObject* resolveSettings(const QJsonObject& parameters, QString* error, BaseInstance** instance = nullptr)
{
    if (instance)
        *instance = nullptr;
    const auto scope = parameters.value("scope").toString("launcher").toLower();
    if (scope == "launcher" || scope == "global")
        return APPLICATION->settings();
    if (scope != "instance") {
        *error = QCoreApplication::translate("OperationService", "Unknown settings scope: %1").arg(scope);
        return nullptr;
    }

    const auto reference = parameters.value("instance").toString();
    if (reference.isEmpty()) {
        *error = QCoreApplication::translate("OperationService", "Instance settings require an instance ID or name.");
        return nullptr;
    }
    auto resolved = LauncherApiModel::InstanceObject::resolve(reference).get();
    if (!resolved) {
        *error = QCoreApplication::translate("OperationService", "Instance not found: %1").arg(reference);
        return nullptr;
    }
    if (instance)
        *instance = resolved;
    return resolved->settings();
}

QJsonObject listSettings(const QJsonObject& parameters, UserInteraction&)
{
    QString error;
    auto settings = resolveSettings(parameters, &error);
    if (!settings)
        return ApiResult::failure(error, 2);

    const auto filter = parameters.value("filter").toString();
    const bool reveal = parameters.value("reveal").toBool(false);
    QJsonArray values;
    for (const auto& key : settings->settingIds()) {
        if (!filter.isEmpty() && !key.contains(filter, Qt::CaseInsensitive))
            continue;
        values.append(describeSetting(settings, settings->getSetting(key), reveal));
    }
    return ApiResult::success(values);
}

QJsonObject getSetting(const QJsonObject& parameters, UserInteraction&)
{
    QString error;
    auto settings = resolveSettings(parameters, &error);
    if (!settings)
        return ApiResult::failure(error, 2);
    const auto key = parameters.value("key").toString();
    const auto setting = settings->getSetting(key);
    if (!setting)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown setting: %1").arg(key), 2);
    return ApiResult::success(describeSetting(settings, setting, parameters.value("reveal").toBool(false)));
}

QJsonObject setSetting(const QJsonObject& parameters, UserInteraction& interaction)
{
    QString error;
    BaseInstance* instance = nullptr;
    auto settings = resolveSettings(parameters, &error, &instance);
    if (!settings)
        return ApiResult::failure(error, 2);
    const auto key = parameters.value("key").toString();
    const auto setting = settings->getSetting(key);
    if (!setting)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown setting: %1").arg(key), 2);
    if (isSensitiveSetting(key) && parameters.value("valueFromCommandLine").toBool())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Sensitive settings must be entered interactively or with --password-stdin."), 2);

    QJsonValue input = parameters.value("value");
    if (input.isUndefined()) {
        const auto value = interaction.input(QCoreApplication::translate("OperationService", "Value for %1").arg(key), isSensitiveSetting(key));
        if (!value)
            return ApiResult::failure(QCoreApplication::translate("OperationService", "A value is required."), 2);
        input = *value;
    }
    const auto current = settings->get(key);
    const auto reference = settingTypeReference(setting, current);
    QVariant converted;
    if (!convertSettingValue(input, reference, &converted, &error))
        return ApiResult::failure(error, 2);
    if (key == "AssetIntegrityTrusted" && converted.toBool())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "An instance can be added to the integrity whitelist only after instance.verify succeeds with trust=true."), 2);
    if (key == "VanillaGameDirectoryMode") {
        if (!QStringList{ "auto", "isolated", "shared" }.contains(converted.toString()))
            return ApiResult::failure(QCoreApplication::translate("OperationService", "Game directory mode must be auto, isolated or shared."), 2);
        if (instance && instance->isRunning())
            return ApiResult::failure(QCoreApplication::translate("OperationService", "Stop the game before changing its directory mode."), 2);
    }
    if (!settings->set(key, converted))
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Could not set %1.").arg(key));
    // Compatibility is gated by the Java location override. Preserve the
    // inherited path and selection mode rather than reviving a stale path.
    if (instance && key == "IgnoreJavaCompatibility" && settings->contains("OverrideJavaLocation") &&
        !settings->get("OverrideJavaLocation").toBool()) {
        const auto inherited = settings->get("JavaPath");
        settings->set("OverrideJavaLocation", true);
        settings->set("JavaPath", inherited);
        if (settings->contains("AutomaticJava"))
            settings->set("AutomaticJava", APPLICATION->settings()->get("AutomaticJavaSwitch"));
    }
    if (instance && (key == "MinMemAlloc" || key == "MaxMemAlloc") && settings->contains("OverrideMemory"))
        settings->set("OverrideMemory", true);
    applyRuntimeDownloadSettings(key);
    if (instance)
        instance->saveNow();
    return ApiResult::success(describeSetting(settings, setting, parameters.value("reveal").toBool(false)));
}

QJsonObject resetSetting(const QJsonObject& parameters, UserInteraction&)
{
    QString error;
    BaseInstance* instance = nullptr;
    auto settings = resolveSettings(parameters, &error, &instance);
    if (!settings)
        return ApiResult::failure(error, 2);
    const auto key = parameters.value("key").toString();
    if (key == "VanillaGameDirectoryMode" && instance && instance->isRunning())
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Stop the game before changing its directory mode."), 2);
    const auto setting = settings->getSetting(key);
    if (!setting)
        return ApiResult::failure(QCoreApplication::translate("OperationService", "Unknown setting: %1").arg(key), 2);
    settings->reset(key);
    applyRuntimeDownloadSettings(key);
    if (instance)
        instance->saveNow();
    return ApiResult::success(describeSetting(settings, setting, parameters.value("reveal").toBool(false)));
}

QJsonObject exportSettings(const QJsonObject& parameters, UserInteraction&)
{
    QString error;
    auto settings = resolveSettings(parameters, &error);
    if (!settings) return ApiResult::failure(error, 2);
    const bool reveal = parameters.value("reveal").toBool(false);
    QJsonObject values;
    int count = 0;
    for (const auto& key : settings->settingIds()) {
        if (isSensitiveSetting(key) && !reveal) continue;
        values.insert(key, variantToJson(settings->get(key)));
        ++count;
    }
    return ApiResult::success(QJsonObject{ { "scope", parameters.value("scope").toString() }, { "values", values },
                                { "count", count }, { "includesSensitive", reveal } });
}

QJsonObject importSettings(const QJsonObject& parameters, UserInteraction&)
{
    QString error;
    BaseInstance* instance = nullptr;
    auto settings = resolveSettings(parameters, &error, &instance);
    if (!settings) return ApiResult::failure(error, 2);
    const auto values = parameters.value("values").toObject();
    if (values.isEmpty()) return ApiResult::failure(QCoreApplication::translate("OperationService", "values must contain at least one setting."), 2);
    const bool allowSensitive = parameters.value("allowSensitive").toBool(false);
    QList<QPair<QString, QVariant>> converted;
    int skipped = 0;
    for (auto it = values.begin(); it != values.end(); ++it) {
        const auto setting = settings->getSetting(it.key());
        if (!setting) { ++skipped; continue; }
        if (isSensitiveSetting(it.key()) && !allowSensitive) return ApiResult::failure(QCoreApplication::translate("OperationService", "Sensitive setting %1 requires allowSensitive=true.").arg(it.key()), 2);
        const auto current = settings->get(it.key());
        QVariant value;
        if (!convertSettingValue(it.value(), settingTypeReference(setting, current), &value, &error))
            return ApiResult::failure(QCoreApplication::translate("OperationService", "%1: %2").arg(it.key(), error), 2);
        converted.append({ it.key(), value });
    }
    for (const auto& pair : converted) {
        settings->set(pair.first, pair.second);
        applyRuntimeDownloadSettings(pair.first);
    }
    if (instance) instance->saveNow();
    return ApiResult::success(QJsonObject{ { "imported", converted.size() }, { "skippedUnknown", skipped }, { "allowSensitive", allowSensitive } });
}
}  // namespace

void registerLauncherApiSettings(LauncherApi& api)
{
    using ApiSupport::schema;
    using ApiSupport::string;
    const auto scope = string("launcher or instance.");
    const auto instance = string("Instance ID, managed name, or display name.");
    const auto key = string("Setting ID.");
    const QJsonObject reveal{ { "type", "boolean" }, { "description", "Reveal sensitive values." }, { "default", false } };
    const QJsonObject allowSensitive{ { "type", "boolean" }, { "description", "Allow sensitive values in the import." }, { "default", false } };

    api.registerOperation({ "settings.list", "List registered settings.",
                            schema({ { "scope", scope }, { "instance", instance }, { "filter", string("Optional key filter.") },
                                     { "reveal", reveal } }, { "scope" }) },
                          listSettings);
    api.registerOperation({ "settings.get", "Read a registered setting.",
                            schema({ { "scope", scope }, { "instance", instance }, { "key", key }, { "reveal", reveal } },
                                   { "scope", "key" }) },
                          getSetting);
    api.registerOperation({ "settings.set", "Set a registered setting.",
                            schema({ { "scope", scope }, { "instance", instance }, { "key", key },
                                     { "value", QJsonObject{ { "description", "JSON value." } } }, { "reveal", reveal } },
                                   { "scope", "key", "value" }) },
                          setSetting);
    api.registerOperation({ "settings.reset", "Reset a registered setting.",
                            schema({ { "scope", scope }, { "instance", instance }, { "key", key }, { "reveal", reveal } },
                                   { "scope", "key" }) },
                          resetSetting);
    api.registerOperation({ "settings.export", "Export registered settings as a JSON values object.",
                            schema({ { "scope", scope }, { "instance", instance }, { "reveal", reveal } }, { "scope" }) },
                          exportSettings);
    api.registerOperation({ "settings.import", "Import a JSON values object into registered settings.",
                            schema({ { "scope", scope }, { "instance", instance }, { "values", QJsonObject{ { "type", "object" } } },
                                     { "allowSensitive", allowSensitive }, { "reveal", reveal } }, { "scope", "values" }) },
                          importSettings);
}
