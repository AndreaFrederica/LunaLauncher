// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryFile>

#include "InstanceStore.h"
#include "net/ChecksumValidator.h"
#include "net/HttpMetaCache.h"

// An enabled store grants no authority to search unrelated launcher profiles.
// Snapshot the owning store before starting any background work.
class ExternalPrismCache {
   public:
    static ExternalPrismCache forInstance(const QString& instance, const InstanceStoreRegistry* registry, const QString& dataRoot)
    {
        if (!registry)
            return {};
        const auto context = registry->contextForInstance(instance);
        const auto& source = context.dataRoot;
        if (source.isEmpty() || QDir(source).canonicalPath() != source)
            return {};
        const auto local = QDir(dataRoot).canonicalPath();
        if (dataRoot.isEmpty() || local.isEmpty() || local != QDir::current().canonicalPath() || QDir(source).isRoot())
            return {};
        // Do not seed overlapping installations, including a Luna data root
        // nested inside an external assets/ or libraries/ tree.
        const auto relative = QDir(source).relativeFilePath(local);
        const auto reverse = QDir(local).relativeFilePath(source);
        if ((!QDir::isAbsolutePath(relative) && !relative.startsWith("../")) ||
            (!QDir::isAbsolutePath(reverse) && !reverse.startsWith("../")))
            return {};
        return { context, local };
    }

    bool hasObjects() const
    {
        if (m_source.dataRoot.isEmpty()) return false;
        const QFileInfo assets(m_source.assetsRoot);
        if (assets.isSymLink() || assets.isJunction() || !assets.isDir()) return false;
        const QFileInfo objects(QDir(m_source.assetsRoot).filePath("objects"));
        return !objects.isSymLink() && !objects.isJunction() && objects.isDir();
    }

    bool seed(const QString& relative, const QString& sha1, qint64 size, HttpMetaCache* cache = nullptr,
              const MetaEntryPtr& entry = {}) const
    {
        static const QRegularExpression digest(QStringLiteral("\\A[0-9A-Fa-f]{40}\\z"));
        if (m_source.dataRoot.isEmpty() || !digest.match(sha1).hasMatch() || (entry && !cache))
            return false;
        if (!relative.startsWith("libraries/") && !relative.startsWith("assets/indexes/") && !relative.startsWith("assets/objects/"))
            return false;
        const auto parts = relative.split('/');
        static const QRegularExpression unsafe(R"([:\\<>"|?*\x00-\x1f]|[. ]$|^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$))",
                                               QRegularExpression::CaseInsensitiveOption);
        for (const auto& part : parts) {
            if (part.isEmpty() || part.contains(unsafe))
                return false;
        }
        const QString target = QDir(m_local).filePath(relative);
        const QFileInfo destination(target);
        if (destination.exists() || destination.isSymLink() || destination.isJunction()
            || (entry && QDir::cleanPath(QFileInfo(entry->getFullPath()).absoluteFilePath()) != target))
            return false;

        // Walk both sides without following symlinks or Windows junctions. Never
        // create directories on the source side, even when a candidate is absent.
        const QFileInfo base(parts.first() == "libraries" ? m_source.librariesRoot : m_source.assetsRoot);
        if (!base.isDir() || base.isSymLink() || base.isJunction() || base.canonicalFilePath() != base.absoluteFilePath())
            return false;
        QDir source(base.absoluteFilePath()), local(m_local);
        const auto parents = parts.mid(0, parts.size() - 1);
        for (const auto& part : parents.sliced(1)) {
            const QFileInfo child(source.filePath(part));
            if (child.isSymLink() || child.isJunction() || !child.isDir() || !source.cd(part))
                return false;
        }
        const QFileInfo candidate(source.filePath(parts.last()));
        if (candidate.isSymLink() || candidate.isJunction() || !candidate.isFile() || (size >= 0 && candidate.size() != size))
            return false;
        // A size-less descriptor must not let an arbitrary, oversized source
        // consume the destination volume before its digest can be checked.
        if (size < 0 && candidate.size() > 512LL * 1024 * 1024)
            return false;
        QFile input(candidate.filePath());
        if (!input.open(QIODevice::ReadOnly))
            return false;
        for (const auto& part : parents) {
            const QFileInfo child(local.filePath(part));
            if (child.isSymLink() || child.isJunction() || (!child.exists() && !local.mkdir(part)) || !local.cd(part))
                return false;
        }
        // Publish a private copy, not a hardlink. QTemporaryFile::rename does
        // not overwrite an existing file if another updater wins the race.
        QTemporaryFile output(local.filePath(".prism-cache-XXXXXX"));
        if (!output.open())
            return false;
        Net::ChecksumValidator checksum(QCryptographicHash::Sha1, sha1);
        Net::ChecksumValidator md5(QCryptographicHash::Md5);
        qint64 remaining = candidate.size();
        while (remaining > 0) {
            const auto block = input.read(qMin<qint64>(remaining, 256 * 1024));
            if (block.isEmpty() || output.write(block) != block.size())
                return false;
            checksum.write(block);
            if (entry) md5.write(block);
            remaining -= block.size();
        }
        if (!input.atEnd() || input.error() != QFile::NoError || !checksum.validate() || !output.flush())
            return false;
        output.close();
        if (output.error() != QFile::NoError || !output.rename(target))
            return false;
        output.setAutoRemove(false);
        if (entry) {
            // As in MetaCacheSink, MD5 tracks subsequent local changes only.
            // No HTTP validators or timestamps are inherited from Prism.
            entry->setMD5Sum(QString::fromLatin1(md5.hash().toHex()));
            entry->setLocalChangedTimestamp(QFileInfo(target).lastModified().toMSecsSinceEpoch());
            entry->setETag({});
            entry->setRemoteChangedTimestamp({});
            entry->setLastRefresh(QDateTime::currentSecsSinceEpoch());
            entry->setCurrentAge(0);
            entry->makeEternal(relative.startsWith("libraries/"));
            if (!entry->isEternal()) entry->setMaximumAge(7 * 86400);
            entry->setStale(false);
            cache->updateEntry(entry);
        }
        return true;
    }

   private:
    ExternalPrismCache() = default;
    ExternalPrismCache(const LauncherDataContext& source, const QString& local) : m_source(source), m_local(local) {}
    LauncherDataContext m_source;
    QString m_local;
};
