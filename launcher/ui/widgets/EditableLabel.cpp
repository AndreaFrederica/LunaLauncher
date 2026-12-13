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

#include "EditableLabel.h"

#include <QAbstractTextDocumentLayout>
#include <QKeyEvent>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QtMath>
#include <QVBoxLayout>

EditableLabel::EditableLabel(QWidget* parent) : QWidget(parent), m_edit(new QTextEdit(this))
{
    auto* layout = new QVBoxLayout();
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_edit);
    setLayout(layout);

    m_edit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_edit->installEventFilter(this);
    m_edit->setFrameStyle(QFrame::NoFrame);
    m_edit->setTabChangesFocus(true);

    m_edit->setAcceptRichText(false);
    setFocusProxy(m_edit);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(m_edit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this](const QSizeF& size) { m_edit->setFixedHeight(qCeil(size.height())); });
    updatePalette();
}

void EditableLabel::setText(const QString& text)
{
    if (text == m_text)
        return;
    // Model refreshes must neither erase a draft nor rebase it onto a different name.
    const bool drafting = m_conflict || m_edit->document()->isModified();
    m_text = text;
    if (drafting)
        m_conflict = true;
    else
        resetText();
}

void EditableLabel::resetText()
{
    m_conflict = false;
    m_edit->setPlainText(m_text);
    m_edit->setAlignment(Qt::AlignHCenter);
    m_edit->document()->clearUndoRedoStacks();
    m_edit->document()->setModified(false);
    m_edit->setFixedHeight(qCeil(m_edit->document()->size().height()));
}

void EditableLabel::cancelEditing()
{
    resetText();
    m_edit->clearFocus();
}

void EditableLabel::updatePalette()
{
    QPalette transparentPalette = palette();
    transparentPalette.setBrush(QPalette::Base, QColorConstants::Transparent);
    m_edit->setPalette(transparentPalette);
}

bool EditableLabel::eventFilter(QObject* watched, QEvent* event)
{
    Q_ASSERT(watched == m_edit);

    switch (event->type()) {
        case QEvent::FocusIn:
            QTimer::singleShot(0, m_edit, [this] {
                if (m_edit->hasFocus() && !m_edit->document()->isModified())
                    m_edit->selectAll();
            });
            return false;
        case QEvent::FocusOut: {
            if (static_cast<QFocusEvent*>(event)->reason() == Qt::PopupFocusReason)
                return false;
            const auto proposed = m_edit->toPlainText();
            const auto before = m_text;
            const bool conflict = m_conflict;
            const bool changed = m_edit->document()->isModified() && proposed != before;
            resetText();
            if (changed && conflict)
                emit editConflict();
            else if (changed)
                emit textChanged(before, proposed);
            return false;
        }
        case QEvent::KeyPress: {
            const auto* keyEvent = static_cast<QKeyEvent*>(event);
            if (keyEvent->key() == Qt::Key_Escape) {
                cancelEditing();
                return true;
            }
            if (keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Return) {
                m_edit->clearFocus();
                return true;
            }
            return false;
        }
        case QEvent::PaletteChange:
            updatePalette();
            return false;
        default:
            return QWidget::eventFilter(watched, event);
    }
}
