#include "LibrariesTask.h"
#include "ExternalPrismCache.h"

#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"

#include "Application.h"

LibrariesTask::LibrariesTask(MinecraftInstance* inst)
{
    m_inst = inst;
}

void LibrariesTask::executeTask()
{
    setStatus(tr("Downloading required library files..."));
    qDebug() << m_inst->name() << ": downloading libraries";
    MinecraftInstance* inst = (MinecraftInstance*)m_inst;
    QString clientError;
    if (!inst->validateClientArtifact(&clientError)) {
        emitFailed(clientError);
        return;
    }

    // Build a list of URLs that will need to be downloaded.
    auto components = inst->getPackProfile();
    auto profile = components->getProfile();

    NetJob::Ptr job{ new NetJob(tr("Libraries for instance %1").arg(inst->name()), APPLICATION->network()) };
    downloadJob.reset(job);

    auto metacache = APPLICATION->metacache();

    const auto external = ExternalPrismCache::forInstance(inst->instanceRoot(), APPLICATION->instanceStores(), APPLICATION->dataRoot());
    auto processArtifactPool = [this, inst, metacache, &external](const QList<LibraryPtr>& pool, QStringList& errors, const QString& localPath) {
        for (auto lib : pool) {
            if (!lib) {
                emitFailed(tr("Null jar is specified in the metadata, aborting."));
                return false;
            }
            auto dls = lib->getDownloads(inst->runtimeContext(), metacache, errors, localPath, nullptr, &external);
            for (auto dl : dls) {
                downloadJob->addNetAction(dl);
            }
        }
        return true;
    };

    QStringList failedLocalLibraries;
    QList<LibraryPtr> libArtifactPool;
    libArtifactPool.append(profile->getLibraries());
    libArtifactPool.append(profile->getNativeLibraries());
    libArtifactPool.append(profile->getMavenFiles());
    for (const auto& agent : profile->getAgents()) {
        libArtifactPool.append(agent.library);
    }
    // External versions/<id> clients are authoritative. Their official cache
    // counterpart is neither the launch input nor a repair source.
    if (!inst->clientArtifactRoute().has_value())
        libArtifactPool.append(profile->getMainJar());
    if (!processArtifactPool(libArtifactPool, failedLocalLibraries, inst->getLocalLibraryPath())) {
        downloadJob.reset();
        return;
    }

    QStringList failedLocalJarMods;
    if (!processArtifactPool(profile->getJarMods(), failedLocalJarMods, inst->jarModsDir())) {
        downloadJob.reset();
        return;
    }

    if (!failedLocalJarMods.empty() || !failedLocalLibraries.empty()) {
        downloadJob.reset();
        QString failed_all = (failedLocalLibraries + failedLocalJarMods).join("\n");
        emitFailed(tr("Some artifacts marked as 'local' are missing their files:\n%1\n\nYou need to either add the files, or removed the "
                      "packages that require them.\nYou'll have to correct this problem manually.")
                       .arg(failed_all));
        return;
    }

    connect(downloadJob.get(), &NetJob::succeeded, this, [this] {
        const auto error = prepareForgeWrapperLibraries(m_inst);
        if (error.isEmpty()) emitSucceeded();
        else emitFailed(error);
    });
    connect(downloadJob.get(), &NetJob::failed, this, &LibrariesTask::jarlibFailed);
    connect(downloadJob.get(), &NetJob::aborted, this, &LibrariesTask::emitAborted);
    connect(downloadJob.get(), &NetJob::progress, this, &LibrariesTask::setProgress);
    connect(downloadJob.get(), &NetJob::stepProgress, this, &LibrariesTask::propagateStepProgress);
    connect(downloadJob.get(), &NetJob::transferRate, this, &LibrariesTask::setTransferRate);

    downloadJob->start();
}

QString LibrariesTask::prepareForgeWrapperLibraries(MinecraftInstance* instance)
{
    const auto profile = instance->getPackProfile()->getProfile();
    if (profile->getMainClass() != QStringLiteral("io.github.zekerzhayard.forgewrapper.installer.Main"))
        return {};

    const auto context = instance->runtimeContext();
    const QDir local(instance->getLocalLibraryPath());
    // ForgeWrapper infers its root from ModLauncher, falling back to NeoForge FMLLoader.
    bool localRoot = false;
    for (const auto& anchor : { QStringLiteral("cpw.mods:modlauncher"), QStringLiteral("net.neoforged.fancymodloader:loader") }) {
        bool found = false;
        for (const auto& lib : profile->getLibraries()) {
            if (lib->artifactPrefix() != anchor)
                continue;
            QStringList jars, natives, native32, native64;
            lib->getApplicableFiles(context, jars, natives, native32, native64, local.absolutePath());
            if (jars.isEmpty()) continue;
            const auto relative = local.relativeFilePath(jars.first());
            localRoot = !relative.startsWith("../") && !QDir::isAbsolutePath(relative);
            found = true;
            break;
        }
        if (found) break;
    }
    if (!localRoot)
        return {};

    auto required = profile->getMavenFiles();
    required.append(profile->getLibraries());
    if (!instance->clientArtifactRoute() && profile->getMainJar())
        required.append(profile->getMainJar());
    QSet<QString> checked;
    for (const auto& lib : required) {
        if (!lib || lib->isNative()) continue;
        const auto path = lib->rawName().toPath(lib->filename(context));
        if (checked.contains(path)) continue;
        checked.insert(path);
        const auto error = lib->ensureInstanceArtifact(context, local.absolutePath());
        if (!error.isEmpty()) return error;
    }
    return {};
}

bool LibrariesTask::canAbort() const
{
    return true;
}

void LibrariesTask::jarlibFailed(QString reason)
{
    emitFailed(tr("Game update failed: it was impossible to fetch the required libraries.\nReason:\n%1").arg(reason));
}

bool LibrariesTask::abort()
{
    if (downloadJob) {
        return downloadJob->abort();
    } else {
        qWarning() << "Prematurely aborted LibrariesTask";
    }
    return true;
}
