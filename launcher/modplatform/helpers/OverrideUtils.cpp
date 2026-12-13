#include "OverrideUtils.h"

#include <QDirIterator>

#include "FileSystem.h"

namespace Override {

void createOverrides(const QString& name, const QString& parent_folder, const QString& override_path)
{
    QString file_path(FS::PathCombine(parent_folder, name + ".txt"));
    if (QFile::exists(file_path))
        FS::deletePath(file_path);

    FS::ensureFilePathExists(file_path);

    QFile file(file_path);
    if (!file.open(QFile::WriteOnly)) {
        qWarning() << "Failed to open file" << file.fileName() << "for writing:" << file.errorString();
        return;
    }

    const QDir root(override_path);
    QDirIterator override_iterator(override_path, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (override_iterator.hasNext()) {
        const auto relative = root.relativeFilePath(override_iterator.next());
        // Line-delimited paths must round-trip even for nested overrides/ folders.
        if (!relative.contains('\n') && !relative.contains('\r')) {
            file.write(relative.toUtf8());
            file.write("\n");
        }
    }

    file.close();
}

QStringList readOverrides(const QString& name, const QString& parent_folder)
{
    QString file_path(FS::PathCombine(parent_folder, name + ".txt"));

    QFile file(file_path);
    if (!file.exists())
        return {};

    QStringList previous_overrides;

    if (!file.open(QFile::ReadOnly)) {
        qWarning() << "Failed to open file" << file.fileName() << "for reading:" << file.errorString();
        return previous_overrides;
    }

    while (!file.atEnd()) {
        auto entry = QString::fromUtf8(file.readLine());
        if (entry.endsWith('\n')) entry.chop(1);
        if (entry.endsWith('\r')) entry.chop(1);
        if (!entry.isEmpty()) previous_overrides.append(entry);
    }

    file.close();

    return previous_overrides;
}

}  // namespace Override
