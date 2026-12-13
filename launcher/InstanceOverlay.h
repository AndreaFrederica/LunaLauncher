// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSet>
#include <QScopeGuard>
#include <QStringList>
#include <QUuid>

#include <filesystem>
#include <map>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <unistd.h>
#endif

namespace InstanceOverlay {
namespace detail {
namespace fs = std::filesystem;
using Path = fs::path;

inline Path native(const QString& name)
{
    if (name.contains(QChar::Null))
        return {};
#ifdef Q_OS_WIN
    return Path(name.toStdWString());
#else
    const auto bytes = QFile::encodeName(name);
    return QFile::decodeName(bytes) == name ? Path(bytes.constData()) : Path{};
#endif
}

inline QString display(const Path& path)
{
#ifdef Q_OS_WIN
    return QString::fromStdWString(path.native());
#else
    return QFile::decodeName(path.c_str());
#endif
}

inline bool validPart(const Path& part)
{
    if (part.empty() || part == "." || part == "..")
        return false;
#ifdef Q_OS_WIN
    const auto name = display(part);
    // No ADS, Win32 trailing-dot/space aliases or DOS devices (even with extensions).
    if (name.contains(':') || name.endsWith('.') || name.endsWith(' '))
        return false;
    const auto base = name.section('.', 0, 0).trimmed().toUpper();
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || base == "CONIN$" || base == "CONOUT$")
        return false;
    if (base.size() == 4 && (base.startsWith("COM") || base.startsWith("LPT")) &&
        (base.back().isDigit() || QStringLiteral("\u00b9\u00b2\u00b3").contains(base.back())))
        return false;
#endif
    return true;
}

enum class Kind { Missing, Directory, File, Unsafe };

inline Kind kind(const Path& path)
{
#ifdef Q_OS_WIN
    // symlink_status alone does not cover all reparse tags, notably junctions.
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Kind::Missing : Kind::Unsafe;
    }
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
        return Kind::Unsafe;
#endif
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (status.type() == fs::file_type::not_found)
        return Kind::Missing;
    if (ec || fs::is_symlink(status))
        return Kind::Unsafe;
    if (fs::is_directory(status))
        return Kind::Directory;
    if (fs::is_regular_file(status) && fs::hard_link_count(path, ec) == 1 && !ec)
        return Kind::File;
    return Kind::Unsafe;
}

inline Path directoryPath(const QString& name)
{
    auto path = native(name);
    if (!path.has_filename() && path != path.root_path())
        path = path.parent_path();
    return path;
}

inline bool validRoot(const Path& root)
{
    if (!root.is_absolute() || root == root.root_path())
        return false;
#ifdef Q_OS_WIN
    if (root.root_name().native().size() != 2 || root.root_name().native().back() != L':')
        return false; // Local drive paths only, not UNC or device namespaces.
#endif
    auto cursor = root.root_path();
    for (const auto& part : root.relative_path()) {
        if (!validPart(part) || kind(cursor /= part) != Kind::Directory)
            return false;
    }
    return true;
}

inline bool overlaps(Path path, const Path& other)
{
    // Compare directory identities as well as spelling (case and short names).
    while (path != path.root_path()) {
        std::error_code ec;
        if (fs::equivalent(path, other, ec) || ec)
            return true;
        path = path.parent_path();
    }
    return false;
}

// Check every component before descending. Missing parents are harmless for
// removals; create them one at a time only when publishing a staged file.
inline Kind inspect(const Path& root, const Path& relative, bool create = false)
{
    if (relative.empty() || relative.has_root_path() || !validRoot(root))
        return Kind::Unsafe;
    auto cursor = root;
    for (const auto& part : relative.parent_path()) {
        if (!validPart(part))
            return Kind::Unsafe;
        cursor /= part;
        auto type = kind(cursor);
        if (type == Kind::Missing) {
            if (!create)
                continue;
            std::error_code ec;
            if (!fs::create_directory(cursor, ec))
                return Kind::Unsafe;
            type = kind(cursor);
        }
        if (type != Kind::Directory)
            return Kind::Unsafe;
    }
    return validPart(relative.filename()) ? kind(cursor / relative.filename()) : Kind::Unsafe;
}

// Treat a world as one unit. A previously absent region file inside an
// existing world is a conflict too, not a new save. Keep exact spelling for
// grants, even on a case-insensitive volume (never broaden a user's choice).
inline Path saveEntry(const Path& relative)
{
    auto part = relative.begin();
    if (part == relative.end())
        return {};
    Path entry = *part;
    const auto first = display(*part).toLower();
    if (first == "minecraft" || first == ".minecraft") {
        if (++part == relative.end())
            return {};
        entry /= *part;
    }
    if (display(*part).compare(QStringLiteral("saves"), Qt::CaseInsensitive) != 0)
        return {};
    if (++part != relative.end())
        entry /= *part;
    return entry;
}

inline QString saveKey(const Path& entry)
{
    return QDir::fromNativeSeparators(display(entry));
}

// Native rename only: QFile::rename can fall back to copy + delete across volumes.
inline bool moveFile(const Path& from, const Path& to)
{
    if (kind(from) != Kind::File || kind(to) != Kind::Missing)
        return false;
    std::error_code ec;
    fs::rename(from, to, ec);
    return !ec;
}

inline bool unlinkFile(const Path& file)
{
    if (kind(file) != Kind::File)
        return false;
#ifdef Q_OS_WIN
    return DeleteFileW(file.c_str());
#else
    return ::unlink(file.c_str()) == 0;
#endif
}

struct Change {
    bool staged = false;
    Path backup;
    bool installed = false;
};
using Plan = std::map<Path, Change>;

inline void rollback(const Path& root, const Plan& plan)
{
    for (auto it = plan.rbegin(); it != plan.rend(); ++it) {
        const auto& [relative, change] = *it;
        const auto target = root / relative;
        if (!change.installed)
            continue;
        const auto type = inspect(root, relative);
        if (type == Kind::Missing || (type == Kind::File && unlinkFile(target)))
            continue;
        // A copied read-only file on Windows can allow rename but deny deletion.
        // Free its slot for the original without touching the backup's attributes.
        const auto rejected = root / native(QStringLiteral(".luna-overlay-") + QUuid::createUuid().toString(QUuid::Id128) + ".rejected");
        if (type == Kind::File && moveFile(target, rejected))
            qWarning() << "Overlay rejected file retained:" << display(rejected);
        else
            qCritical() << "Overlay could not undo installation:" << display(target);
    }
    for (const auto& [relative, change] : plan) {
        if (!change.backup.empty() && (inspect(root, relative) != Kind::Missing || !moveFile(change.backup, root / relative)))
            qCritical() << "Overlay recovery required; retained" << display(change.backup) << "for" << display(root / relative);
    }
}
} // namespace detail

// Advisory pass for the prompt. Only list immediate save children, not every
// region file. Missing a conflict here cannot grant permission at commit.
inline QStringList saveConflicts(const QString& destination, const QString& staging, const QStringList& absoluteRemovals)
{
    using namespace detail;
    const auto root = directoryPath(destination);
    const auto source = directoryPath(staging);
    if (!validRoot(root) || !validRoot(source) || overlaps(root, source) || overlaps(source, root))
        return {};

    QSet<QString> conflicts;
    const auto consider = [&](const Path& entry) {
        if (entry.empty() || !validPart(entry.filename()))
            return;
        const auto type = inspect(root, entry);
        if (type == Kind::File || type == Kind::Directory)
            conflicts.insert(saveKey(entry));
    };
    for (const auto& removal : absoluteRemovals) {
        const auto relative = native(removal).lexically_relative(root);
        const auto entry = saveEntry(relative);
        if (!entry.empty() && !conflicts.contains(saveKey(entry)) && inspect(root, relative) == Kind::File)
            consider(entry);
    }
    for (const auto& folder : { "minecraft/saves", ".minecraft/saves", "saves" }) {
        const auto saves = native(QString::fromLatin1(folder));
        if (inspect(source, saves) != Kind::Directory || inspect(root, saves) != Kind::Directory)
            continue;
        std::error_code ec;
        fs::directory_iterator entries(source / saves, ec), end;
        for (; !ec && entries != end; entries.increment(ec))
            consider(saves / entries->path().filename());
    }
    QStringList result = conflicts.values();
    result.sort();
    return result;
}

// Caller owns staging and must exclude concurrent writers to both trees.
// Unlike FS::overrideFolder this never merges directories by recursive overwrite.
// Only regular files participate. Backups live outside staging, with no automatic
// cleanup on failure. This is rollback on I/O errors, not crash recovery.
inline bool apply(const QString& destination, const QString& staging, const QStringList& absoluteRemovals,
                  const QSet<QString>& approvedSaves = {})
{
    using namespace detail;
    const auto root = directoryPath(destination);
    const auto source = directoryPath(staging);
    if (!validRoot(root) || !validRoot(source) || overlaps(root, source) || overlaps(source, root))
        return false;

    // publishUpdate writes managed fields through the live settings object.
    // Never replace its backing file with the staged pack defaults, even
    // temporarily while a SettingsObject::Lock defers the next save.
    const auto isConfig = [](const Path& relative) {
        return display(relative).compare(QStringLiteral("instance.cfg"), Qt::CaseInsensitive) == 0;
    };
    Plan plan;
    for (const auto& removal : absoluteRemovals) {
        const auto path = native(removal);
        if (!path.is_absolute())
            return false;
        for (const auto& part : path.relative_path()) {
            if (!validPart(part))
                return false;
        }
        const auto relative = path.lexically_relative(root);
        if (relative.empty() || *relative.begin() == ".." || relative == ".")
            return false;
        if (isConfig(relative))
            return false;
        plan.try_emplace(relative);
    }

    std::error_code ec;
    fs::recursive_directory_iterator entries(source, ec), end;
    for (; !ec && entries != end; entries.increment(ec)) {
        const auto& path = entries->path();
        if (!validPart(path.filename()))
            return false;
        const auto type = kind(path);
        if (type == Kind::Directory)
            continue;
        if (type != Kind::File)
            return false;
        const auto relative = path.lexically_relative(source);
        if (isConfig(relative)) {
            if (inspect(root, relative) != Kind::File)
                return false;
            continue;
        }
        plan[relative].staged = true;
    }
    if (ec)
        return false;

    // Filter the merged plan before making any backups. Re-evaluate the live
    // world on each retry: a save created since the prompt is protected too.
    std::map<Path, bool> allowed;
    for (auto it = plan.begin(); it != plan.end();) {
        const auto entry = saveEntry(it->first);
        if (!entry.empty()) {
            auto [decision, first] = allowed.try_emplace(entry, false);
            if (first) {
                const auto existing = inspect(root, entry);
                if (existing == Kind::Unsafe)
                    return false;
                decision->second = existing == Kind::Missing || approvedSaves.contains(saveKey(entry));
            }
            if (!decision->second) {
                it = plan.erase(it);
                continue;
            }
        }
        ++it;
    }
    for (const auto& item : plan) {
        const auto type = inspect(root, item.first);
        if (type != Kind::File && type != Kind::Missing)
            return false;
    }

    auto undo = qScopeGuard([&] { rollback(root, plan); });
    const auto prefix = QStringLiteral(".luna-overlay-") + QUuid::createUuid().toString(QUuid::Id128) + '-';
    qsizetype index = 0;
    for (auto& [relative, change] : plan) {
        const auto type = inspect(root, relative);
        if (type == Kind::Missing)
            continue;
        auto backup = root / native(prefix + QString::number(index++) + ".bak");
        if (type != Kind::File || !moveFile(root / relative, backup))
            return false;
        change.backup = std::move(backup);
    }

    for (auto& [relative, change] : plan) {
        if (!change.staged)
            continue;
        if (inspect(source, relative) != Kind::File || inspect(root, relative, true) != Kind::Missing)
            return false;
        // A failed copy may leave a partial file. Never publish it at the target.
        const auto pending = root / native(prefix + "pending");
        if (kind(pending) != Kind::Missing)
            return false;
        if (!fs::copy_file(source / relative, pending, fs::copy_options::none, ec) || !moveFile(pending, root / relative)) {
            if (kind(pending) == Kind::File && !unlinkFile(pending))
                qWarning() << "Overlay temporary file retained:" << display(pending);
            return false;
        }
        change.installed = true;
    }

    undo.dismiss();
    for (const auto& [relative, change] : plan) {
        if (!change.backup.empty() && !unlinkFile(change.backup))
            qWarning() << "Overlay committed; obsolete backup retained:" << display(change.backup) << "for" << display(root / relative);
    }
    return true;
}
} // namespace InstanceOverlay
