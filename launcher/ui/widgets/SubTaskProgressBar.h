// SPDX-License-Identifier: GPL-3.0-only
/*
 *  PrismLaucher - Minecraft Launcher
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
 *
 */
#pragma once

#include <QWidget>
#include <QJsonArray>
#include "QObjectPtr.h"

namespace Ui {
class SubTaskProgressBar;
}

class SubTaskProgressBar : public QWidget {
    Q_OBJECT

   public:
    static unique_qobject_ptr<SubTaskProgressBar> create(QWidget* parent = nullptr);

    SubTaskProgressBar(QWidget* parent = nullptr);
    ~SubTaskProgressBar();

    void setRange(int min, int max);
    void setValue(int value);
    void setFormat(const QString& format);
    void setStatus(QString status);
    void setDetails(QString details);
    void setSegments(const QJsonArray& segments, qint64 total);

   protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

   private:
    QJsonArray m_segments;
    qint64 m_total = 0;

   private:
    Ui::SubTaskProgressBar* ui;
};
