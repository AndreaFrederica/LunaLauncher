// SPDX-License-Identifier: GPL-3.0-only
#include "LibraryUtils.h"
#include <QFileInfo>
#include <QDebug>
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        const auto name = QString::fromLocal8Bit(argv[i]);
        auto path = LibraryUtils::find(name);
        qInfo() << name << path;
        if (name.startsWith("missing-") ? !path.isEmpty() : !QFileInfo(path).isFile() || QFileInfo(path).fileName() != name)
            return i;
    }
    return argc < 3;
}
