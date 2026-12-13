// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2026 TheKodeToad <TheKodeToad@proton.me>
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

#include <QWidget>

class QTextEdit;

class EditableLabel : public QWidget {
    Q_OBJECT
   public:
    explicit EditableLabel(QWidget* parent);
    void setText(const QString& text);
    void cancelEditing();
    bool eventFilter(QObject* watched, QEvent* event) override;

   signals:
    void textChanged(const QString& before, const QString& after);
    void editConflict();

   private:
    void resetText();
    void updatePalette();

    QTextEdit* m_edit;
    QString m_text;
    bool m_conflict = false;
};
