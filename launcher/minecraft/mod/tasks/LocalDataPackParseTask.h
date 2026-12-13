// SPDX-FileCopyrightText: 2022 Rachel Powers <508861+Ryex@users.noreply.github.com>
//
// SPDX-License-Identifier: GPL-3.0-only

/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Rachel Powers <508861+Ryex@users.noreply.github.com>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <atomic>
#include <QImage>

#include <QDebug>
#include <QObject>

#include "minecraft/mod/DataPack.h"

#include "tasks/Task.h"

namespace DataPackUtils {

enum class ProcessingLevel { Full, BasicInfoOnly };

bool process(DataPack* pack, ProcessingLevel level = ProcessingLevel::Full, QImage* image = nullptr);

bool processZIP(DataPack* pack, ProcessingLevel level = ProcessingLevel::Full, QImage* image = nullptr);
bool processFolder(DataPack* pack, ProcessingLevel level = ProcessingLevel::Full, QImage* image = nullptr);

bool processMCMeta(DataPack* pack, QByteArray&& raw_data);

QString processComponent(const QJsonValue& value, bool strikethrough = false, bool underline = false);

bool processPackPNG(const DataPack* pack, QByteArray&& raw_data, QImage* image = nullptr);

/// processes ONLY the pack.png (rest of the pack may be invalid)
bool processPackPNG(const DataPack* pack);

/** Checks whether a file is valid as a data pack or not. */
bool validate(QFileInfo file);

/** Checks whether a file is valid as a resource pack or not. */
bool validateResourcePack(QFileInfo file);

}  // namespace DataPackUtils

class LocalDataPackParseTask : public Task {
    Q_OBJECT
   public:
    explicit LocalDataPackParseTask(const QFileInfo& file);

    void executeTask() override;

    bool canAbort() const override { return true; }
    bool abort() override { m_aborted.store(true); return true; }
    void applyTo(DataPack& pack) const;

   private:
    const QFileInfo m_file;
    std::atomic<bool> m_aborted = false;
    int m_format = 0;
    std::pair<int, int> m_minimum, m_maximum;
    QString m_description;
    QImage m_image;
};
