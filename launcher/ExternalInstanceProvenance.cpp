// SPDX-License-Identifier: GPL-3.0-only
#include "ExternalInstanceProvenance.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>

#include <algorithm>

namespace {

ExternalLauncherEvidence evidence(const ExternalLauncherRecognizer& recognizer)
{
    ExternalLauncherEvidence result;
    result.providerId = recognizer.id;
    result.displayName = recognizer.displayName;
    result.iconId = recognizer.iconId;
    return result;
}

void findMarkers(const QString& root, const QStringList& markers, QStringList& matches)
{
    auto current = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    for (int depth = 0; depth <= 4 && !current.isEmpty(); ++depth) {
        const QDir directory(current);
        for (const auto& marker : markers) {
            const auto path = directory.filePath(marker);
            if (QFileInfo::exists(path))
                matches.append(QDir(root).relativeFilePath(path));
        }
        const auto parent = QDir::cleanPath(directory.filePath(QStringLiteral("..")));
        if (parent == current) break;
        current = parent;
    }
}

ExternalLauncherRecognizer makeProfileRecognizer(const QString& id, const QString& name, const QString& marker,
                                                 std::function<QStringList(const QJsonObject&)> signature = {},
                                                 bool allowEmptyObject = false, bool versionOnly = false)
{
    ExternalLauncherRecognizer result{ id, name, id, 0, true };
    result.detect = [result, marker, signature, allowEmptyObject, versionOnly](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        const auto roots = versionOnly ? QStringList{ context.versionRoot } : context.profileRoots;
        for (const auto& root : roots) {
            if (root.isEmpty()) continue;
            const auto path = QDir(root).filePath(marker);
            const auto profile = context.readProfile(path);
            if (!profile || (profile->isEmpty() && !allowEmptyObject)) continue;
            if (signature) {
                found.matchedFields = signature(*profile);
                if (found.matchedFields.isEmpty()) continue;
            }
            found.matchedPaths.append(QDir(context.root).relativeFilePath(path));
            found.confidence = 90;
            break;
        }
        return found;
    };
    return result;
}

bool hasLunaMmcMarker(const ExternalLauncherProbeContext& context, QStringList* matchedFields = nullptr)
{
    const auto& root = context.root;
    const auto profile = context.readProfile(QDir(root).filePath(QStringLiteral("mmc-pack.json")));
    if (!profile)
        return false;
    const auto marker = profile->value(QStringLiteral("luna")).toObject();
    const bool generatedByLuna = marker.value(QStringLiteral("generatedBy")).toString().compare(QStringLiteral("LunaLauncher"), Qt::CaseInsensitive) == 0;
    const bool vanillaCompatibility = marker.value(QStringLiteral("format")).toString() == QStringLiteral("vanilla-compatible-mmc");
    if (generatedByLuna && vanillaCompatibility && matchedFields) {
        matchedFields->append(QStringLiteral("luna.generatedBy"));
        matchedFields->append(QStringLiteral("luna.format"));
    }
    if (generatedByLuna && vanillaCompatibility)
        return true;

    // Compatibility with Luna packs created before the explicit marker was
    // introduced. A native MMC/Prism instance has instance.cfg; a vanilla
    // profile under versions/ (or a shared vanilla root with versions/) does
    // not. Luna is currently the only MMC implementation that creates this
    // component graph for that layout.
    const auto instanceCfg = QDir(root).filePath(QStringLiteral("instance.cfg"));
    const auto versions = QDir(root).filePath(QStringLiteral("versions"));
    const auto parentIsVersions = QFileInfo(root).dir().dirName().compare(QStringLiteral("versions"), Qt::CaseInsensitive) == 0;
    const bool hasVersionDirectory = QFileInfo(versions).isDir() || parentIsVersions;
    if (!QFileInfo::exists(instanceCfg) && hasVersionDirectory) {
        if (matchedFields)
            matchedFields->append(QStringLiteral("legacy-luna-mmc-layout"));
        return true;
    }
    return false;
}

ExternalLauncherRecognizer makeHmcl()
{
    ExternalLauncherRecognizer result{ QStringLiteral("hmcl"), QStringLiteral("HMCL"), QStringLiteral("hmcl"), 0, true };
    result.detect = [result](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        // HMCL identifies an instance through its filesystem metadata. An
        // arbitrary top-level field in a Mojang version JSON is not an HMCL
        // signature: Luna may preserve such extension fields when exporting.
        findMarkers(context.root, { QStringLiteral("hmclversion.json"), QStringLiteral("hmclversion.cfg"), QStringLiteral(".hmcl"), QStringLiteral("hmcl") }, found.matchedPaths);
        found.confidence = found.matchedPaths.isEmpty() ? 0 : 75;
        if (context.version.value("mainClass").toString() == "org.jackhuang.hmcl.HMCLMultiMCBootstrap") {
            const auto libraries = context.version.value("libraries").toArray();
            if (std::any_of(libraries.begin(), libraries.end(), [](const auto& item) {
                return item.toObject().value("name").toString().startsWith("org.jackhuang.hmcl:mmc-bootstrap:");
            })) {
                found.matchedFields.append("mainClass+org.jackhuang.hmcl:mmc-bootstrap");
                found.confidence = 95;
            }
        }
        found.canReadInstanceSettings = !found.matchedPaths.isEmpty();
        found.canEditCanonicalMetadata = !found.matchedPaths.isEmpty();
        return found;
    };
    return result;
}

ExternalLauncherRecognizer makePcl()
{
    ExternalLauncherRecognizer result{ QStringLiteral("pcl"), QStringLiteral("PCL"), QStringLiteral("pcl"), 0, true };
    result.detect = [result](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        // PCL stores instance metadata in PCL.ini/PCL/Setup.ini. The
        // version JSON itself has no standard top-level "PCL" marker.
        findMarkers(context.root, { QStringLiteral("PCL"), QStringLiteral("PCL.ini"), QStringLiteral("PCL.ini.json") }, found.matchedPaths);
        found.confidence = found.matchedPaths.isEmpty() ? 0 : 75;
        found.canReadInstanceSettings = found.confidence > 0;
        found.canEditCanonicalMetadata = found.confidence >= 75;
        return found;
    };
    return result;
}

ExternalLauncherRecognizer makePclCe()
{
    ExternalLauncherRecognizer result{ "pcl-ce", "PCL Community Edition", "pcl", 0, true };
    result.detect = [result](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        if (context.versionRoot.isEmpty()) return found;
        const auto path = QDir(context.versionRoot).filePath("PCL/config.v1.yml");
        if (QFileInfo(path).isFile()) {
            found.matchedPaths.append(QDir(context.root).relativeFilePath(path));
            found.confidence = 95;
        }
        return found;
    };
    return result;
}

ExternalLauncherRecognizer makeZalith()
{
    ExternalLauncherRecognizer result{ "zalith", "Zalith Launcher", "zalith", 0, true };
    result.detect = [result](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        if (context.versionRoot.isEmpty()) return found;
        const QDir directory(QDir(context.versionRoot).filePath("ZalithLauncher"));
        if (!directory.exists()) return found;
        for (const auto& marker : { "version.config", "VersionConfig.json", "ZalithVersion.cfg", "VersionInfo.json" }) {
            const auto path = directory.filePath(marker);
            const auto profile = context.readProfile(path);
            if (profile && !profile->isEmpty())
                found.matchedPaths.append(QDir(context.root).relativeFilePath(path));
        }
        if (!found.matchedPaths.isEmpty())
            found.confidence = 90;
        return found;
    };
    return result;
}

ExternalLauncherRecognizer makeMmc()
{
    ExternalLauncherRecognizer result{ QStringLiteral("mmc"), QStringLiteral("MultiMC / Prism"), QStringLiteral("mmc"), 0, true };
    result.detect = [result](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        // Luna's compatibility profile is a distinct producer. Do not also
        // report it as an ambiguous generic MMC/Prism profile.
        if (hasLunaMmcMarker(context))
            return found;
        findMarkers(context.root, { QStringLiteral("instance.cfg"), QStringLiteral("mmc-pack.json"), QStringLiteral("patches") }, found.matchedPaths);
        found.confidence = found.matchedPaths.isEmpty() ? 0 : 85;
        found.canReadInstanceSettings = found.confidence > 0;
        found.canEditCanonicalMetadata = QFileInfo(QDir(context.root).filePath(QStringLiteral("instance.cfg"))).exists();
        return found;
    };
    return result;
}

ExternalLauncherRecognizer makeLunaMmc()
{
    ExternalLauncherRecognizer result{ QStringLiteral("luna"), QStringLiteral("Luna Launcher (MMC compatibility)"), QStringLiteral("luna"), 100, true };
    result.detect = [result](const ExternalLauncherProbeContext& context) {
        auto found = evidence(result);
        if (!hasLunaMmcMarker(context, &found.matchedFields))
            return found;
        found.matchedPaths.append(QStringLiteral("mmc-pack.json"));
        found.version = QStringLiteral("vanilla-compatible");
        found.confidence = 100;
        found.canReadInstanceSettings = true;
        found.canEditCanonicalMetadata = true;
        return found;
    };
    return result;
}

ExternalLauncherRecognizer makeMojang()
{
    ExternalLauncherRecognizer result{ QStringLiteral("mojang"), QStringLiteral("官方原版"), QStringLiteral("vanilla"), -100, true };
    result.detect = [result](const ExternalLauncherProbeContext&) {
        auto found = evidence(result);
        found.confidence = 50;
        found.matchedFields.append(QStringLiteral("standard-version-json"));
        return found;
    };
    return result;
}

} // namespace

ExternalLauncherProbeContext::ExternalLauncherProbeContext(QString root, VanillaInstanceLayout layout, QJsonObject version)
    : root(std::move(root)), layout(std::move(layout)), version(std::move(version))
{
    profileRoots = { this->root, this->layout.gameRoot };
    if (!this->layout.versionJson.isEmpty()) {
        versionRoot = QFileInfo(this->layout.versionJson).absolutePath();
        profileRoots.append(versionRoot);
    }
    if (!this->layout.versionsRoot.isEmpty()) {
        const QFileInfo gameDirectory(QFileInfo(this->layout.versionsRoot).absolutePath());
        profileRoots.append(gameDirectory.filePath());
        if (gameDirectory.fileName().compare(".minecraft", Qt::CaseInsensitive) == 0)
            profileRoots.append(gameDirectory.absolutePath());
    }
    profileRoots.removeAll(QString());
    profileRoots.removeDuplicates();
}

std::optional<QJsonObject> ExternalLauncherProbeContext::readProfile(const QString& path) const
{
    const auto cached = m_profiles.constFind(path);
    if (cached != m_profiles.cend())
        return *cached;

    std::optional<QJsonObject> profile;
    constexpr qint64 maxMetadataBytes = 4 * 1024 * 1024;
    const QFileInfo metadata(path);
    QFile file(path);
    if (metadata.isFile() && metadata.size() <= maxMetadataBytes && file.open(QIODevice::ReadOnly)) {
        const auto bytes = file.read(maxMetadataBytes + 1);
        if (bytes.size() <= maxMetadataBytes) {
            const auto document = QJsonDocument::fromJson(bytes);
            if (document.isObject())
                profile = document.object();
        }
    }
    m_profiles.insert(path, profile);
    return profile;
}

QJsonObject ExternalLauncherEvidence::toJson() const
{
    return { { "providerId", providerId }, { "displayName", displayName }, { "version", version },
             { "iconId", iconId }, { "matchedPaths", QJsonArray::fromStringList(matchedPaths) },
             { "matchedFields", QJsonArray::fromStringList(matchedFields) }, { "confidence", confidence },
             { "canReadInstanceSettings", canReadInstanceSettings },
             { "canEditCanonicalMetadata", canEditCanonicalMetadata } };
}

QJsonObject ExternalInstanceProvenance::toJson() const
{
    QJsonArray providersJson;
    for (const auto& provider : providers)
        providersJson.append(provider.toJson());
    return { { "providers", providersJson }, { "primaryProvider", primaryProvider }, { "mixed", mixed }, { "badgeId", badgeId } };
}

bool ExternalInstanceProvenance::hasProvider(const QString& providerId) const
{
    return std::any_of(providers.cbegin(), providers.cend(), [&providerId](const auto& provider) {
        return provider.providerId.compare(providerId, Qt::CaseInsensitive) == 0;
    });
}

ExternalLauncherRecognizerRegistry& ExternalLauncherRecognizerRegistry::instance()
{
    static ExternalLauncherRecognizerRegistry registry;
    return registry;
}

ExternalLauncherRecognizerRegistry::ExternalLauncherRecognizerRegistry()
{
    registerRecognizer(makeHmcl());
    registerRecognizer(makePcl());
    registerRecognizer(makePclCe());
    registerRecognizer(makeZalith());
    registerRecognizer(makeProfileRecognizer("hmcl-pe", "HMCL-PE", "hmclpe.cfg", [](const QJsonObject& profile) -> QStringList {
        if (profile.value("gameDirSetting").isObject() && profile.value("ramSetting").isObject() &&
            (profile.value("boatLauncherSetting").isObject() || profile.value("pojavLauncherSetting").isObject()))
            return { "gameDirSetting", "ramSetting", profile.value("boatLauncherSetting").isObject() ? "boatLauncherSetting" : "pojavLauncherSetting" };
        return {};
    }, false, true));
    registerRecognizer(makeProfileRecognizer("colormc", "ColorMC", "game.json", [](const QJsonObject& profile) -> QStringList {
        if (!profile.value("UUID").toString().isEmpty() && !profile.value("Name").toString().isEmpty() &&
            !profile.value("Version").toString().isEmpty() && profile.value("Loader").isDouble() && profile.value("Modpack").isBool())
            return { "UUID", "Name", "Version", "Loader", "Modpack" };
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("fcl", "Fold Craft Launcher", "fclversion.cfg"));
    // b-launcher omits default settings from the serialized object.
    registerRecognizer(makeProfileRecognizer("b-launcher", "b-launcher", "blb-instance.json", {}, true));
    registerRecognizer(makeProfileRecognizer("amlauncher", "AMLauncher", "aml_version.json", [](const QJsonObject& profile) -> QStringList {
        if (profile.value("game_version").isString() && !profile.value("loader").toString().isEmpty() &&
            profile.value("loader_version").isString() && profile.value("pack_name").isString())
            return { "game_version", "loader", "loader_version", "pack_name" };
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("blockhelm", "BlockHelm Launcher", "BHL/instance-settings.json", [](const QJsonObject& profile) -> QStringList {
        if (!profile.value("VersionName").toString().isEmpty() && profile.value("MinecraftVersion").isString() &&
            profile.value("MemoryMb").isDouble())
            return { "VersionName", "MinecraftVersion", "MemoryMb" };
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("bakaxl", "BakaXL", "package.info", [](const QJsonObject& profile) -> QStringList {
        if (profile.value("uuid").toString().isEmpty())
            return {};
        for (const auto& item : profile.value("components").toArray()) {
            const auto component = item.toObject();
            if (component.value("uid").toString() == "net.minecraft" && !component.value("version").toString().isEmpty())
                return { "uuid", "components.net.minecraft" };
        }
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("curseforge", "CurseForge App", "minecraftinstance.json", [](const QJsonObject& profile) -> QStringList {
        if (profile.value("gameVersion").isString() && (profile.value("baseModLoader").isObject() || profile.value("installedAddons").isArray()))
            return { "gameVersion", profile.value("baseModLoader").isObject() ? "baseModLoader" : "installedAddons" };
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("ftb", "FTB App", "instance.json", [](const QJsonObject& profile) -> QStringList {
        if (profile.value("uuid").isString() && profile.value("id").isDouble() && profile.value("versionId").isDouble() &&
            profile.value("mcVersion").isString() && profile.value("modLoader").isString())
            return { "uuid", "id", "versionId", "mcVersion", "modLoader" };
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("atlauncher", "ATLauncher", "instance.json", [](const QJsonObject& profile) -> QStringList {
        const auto launcher = profile.value("launcher").toObject();
        if (launcher.value("name").isString() && (launcher.value("version").isString() || launcher.value("enableEditingMods").isBool()))
            return { "launcher.name", launcher.value("version").isString() ? "launcher.version" : "launcher.enableEditingMods" };
        return {};
    }));
    registerRecognizer(makeProfileRecognizer("xmcl", "X Minecraft Launcher", "instance.json", [](const QJsonObject& profile) -> QStringList {
        const auto runtime = profile.value("runtime").toObject();
        if (runtime.value("minecraft").isString() && profile.value("name").isString() && profile.contains("assignMemory"))
            return { "runtime.minecraft", "name", "assignMemory" };
        return {};
    }));
    registerRecognizer(makeLunaMmc());
    registerRecognizer(makeMmc());
    registerRecognizer(makeMojang());
}

void ExternalLauncherRecognizerRegistry::registerRecognizer(ExternalLauncherRecognizer recognizer)
{
    if (recognizer.id.trimmed().isEmpty() || !recognizer.detect)
        return;
    for (auto& existing : m_recognizers) {
        if (existing.id.compare(recognizer.id, Qt::CaseInsensitive) == 0) {
            // Packaged recognizers are authoritative for their own ID. An
            // installed script may add a new provider, but cannot silently
            // replace HMCL/PCL/MMC detection rules.
            if (existing.builtIn && !recognizer.builtIn)
                return;
            existing = std::move(recognizer);
            return;
        }
    }
    m_recognizers.append(std::move(recognizer));
}

QList<ExternalLauncherRecognizer> ExternalLauncherRecognizerRegistry::recognizers() const
{
    return m_recognizers;
}

ExternalInstanceProvenance ExternalLauncherRecognizerRegistry::detect(const ExternalLauncherProbeContext& context) const
{
    ExternalInstanceProvenance result;
    // Vanilla imports generate a compatibility config for HMCL. Display the
    // evidence taken before conversion so that file cannot become a source.
    QFile source(QDir(context.root).filePath("luna-imported/source-provenance.json"));
    if (source.open(QIODevice::ReadOnly) && source.size() <= 64 * 1024) {
        const auto saved = QJsonDocument::fromJson(source.readAll()).object().value("providers").toArray();
        for (const auto& item : saved) {
            const auto entry = item.toObject();
            const auto id = entry.value("providerId").toString();
            const auto recognizer = std::find_if(m_recognizers.cbegin(), m_recognizers.cend(), [&id](const auto& candidate) {
                return candidate.id == id;
            });
            if (recognizer == m_recognizers.cend() || result.hasProvider(id)) continue;
            auto found = evidence(*recognizer);
            found.confidence = std::clamp(entry.value("confidence").toInt(), 0, 100);
            if (!found.confidence) continue;
            found.version = entry.value("version").toString();
            for (const auto& path : entry.value("matchedPaths").toArray())
                if (path.isString()) found.matchedPaths.append(path.toString());
            for (const auto& field : entry.value("matchedFields").toArray())
                if (field.isString()) found.matchedFields.append(field.toString());
            result.providers.append(std::move(found));
        }
    }
    const bool imported = !result.providers.isEmpty();
    for (const auto& recognizer : m_recognizers) {
        auto found = recognizer.detect(context);
        auto saved = std::find_if(result.providers.begin(), result.providers.end(), [&found](const auto& provider) {
            return provider.providerId == found.providerId;
        });
        if (saved != result.providers.end()) {
            saved->canReadInstanceSettings = found.canReadInstanceSettings;
            saved->canEditCanonicalMetadata = found.canEditCanonicalMetadata;
        } else if (found.confidence > 0 && !(imported && recognizer.id == "hmcl")) {
            result.providers.append(std::move(found));
        }
    }
    if (result.hasProvider("pcl-ce"))
        result.providers.removeIf([](const auto& item) { return item.providerId == "pcl"; });
    const auto hasNonBaseline = std::any_of(result.providers.cbegin(), result.providers.cend(), [](const auto& item) {
        return item.providerId != QStringLiteral("mojang");
    });
    if (hasNonBaseline) {
        result.providers.erase(std::remove_if(result.providers.begin(), result.providers.end(), [](const auto& item) {
            return item.providerId == QStringLiteral("mojang");
        }), result.providers.end());
    }
    std::stable_sort(result.providers.begin(), result.providers.end(), [](const auto& left, const auto& right) {
        return left.confidence > right.confidence;
    });
    if (result.providers.isEmpty()) {
        auto fallback = makeMojang().detect(context);
        result.providers.append(fallback);
    }
    result.primaryProvider = result.providers.first().providerId;
    result.mixed = result.providers.size() > 1;
    result.badgeId = result.mixed ? QStringLiteral("mixed") : result.primaryProvider;
    return result;
}

