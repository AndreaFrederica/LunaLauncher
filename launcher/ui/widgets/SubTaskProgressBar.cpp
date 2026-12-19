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

#include "SubTaskProgressBar.h"
#include "ui_SubTaskProgressBar.h"
#include <QPainter>
#include <QEvent>
#include <QStyleOptionProgressBar>
#include <QStyle>

unique_qobject_ptr<SubTaskProgressBar> SubTaskProgressBar::create(QWidget* parent)
{
    auto progress_bar = new SubTaskProgressBar(parent);
    return unique_qobject_ptr<SubTaskProgressBar>(progress_bar);
}

SubTaskProgressBar::SubTaskProgressBar(QWidget* parent) : QWidget(parent), ui(new Ui::SubTaskProgressBar)
{
    ui->setupUi(this);
    ui->progressBar->installEventFilter(this);
    ui->statusLabel->setTextFormat(Qt::PlainText);
    ui->statusDetailsLabel->setTextFormat(Qt::PlainText);
}
SubTaskProgressBar::~SubTaskProgressBar()
{
    delete ui;
}

void SubTaskProgressBar::setRange(int min, int max)
{
    ui->progressBar->setRange(min, max);
}

void SubTaskProgressBar::setValue(int value)
{
    ui->progressBar->setValue(value);
}

void SubTaskProgressBar::setFormat(const QString& format)
{
    ui->progressBar->setFormat(format);
}

void SubTaskProgressBar::setStatus(QString status)
{
    ui->statusLabel->setText(status);
}

void SubTaskProgressBar::setDetails(QString details)
{
    ui->statusDetailsLabel->setToolTip(details);
    ui->statusDetailsLabel->setText(ui->statusDetailsLabel->fontMetrics().elidedText(details, Qt::ElideMiddle, 260));
}

void SubTaskProgressBar::setSegments(const QJsonArray& segments, qint64 total)
{
    if (m_segments == segments && m_total == total) return;
    m_segments = segments;
    m_total = total;
    ui->progressBar->update();
}

bool SubTaskProgressBar::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() != QEvent::Paint || watched != ui->progressBar || m_total <= 0 || m_segments.size() < 2)
        return QWidget::eventFilter(watched, event);

    auto* bar = ui->progressBar;
    QStyleOptionProgressBar option;
    option.initFrom(bar);
    option.state |= QStyle::State_Horizontal;
    option.minimum = 0;
    option.maximum = 100000;
    option.textVisible = false;
    option.invertedAppearance = bar->invertedAppearance();

    // Reserve a single stable label for the entire file, even as the number of parts changes.
    const int labelWidth = bar->isTextVisible() ? bar->fontMetrics().horizontalAdvance(QStringLiteral("100%")) + 8 : 0;
    const int width = bar->width() - labelWidth;
    if (width <= 0)
        return QWidget::eventFilter(watched, event);

    QPainter painter(bar);
    auto* style = bar->style();
    const auto direction = bar->layoutDirection();
    const auto scale = double(width) / m_total;
    // Paint the theme's outer frame once, with no interior borders or rounded caps.
    option.rect = QStyle::visualRect(direction, bar->rect(), QRect(0, 0, width, bar->height()));
    option.progress = 0;
    style->drawControl(QStyle::CE_ProgressBar, &option, &painter, bar);
    QRegion filled;
    for (const auto& value : m_segments) {
        const auto part = value.toArray();
        const auto start = part.at(0).toInteger();
        const auto length = part.at(1).toInteger();
        if (length <= 0)
            continue;
        const int left = qRound(start * scale);
        const int end = qRound((start + qBound<qint64>(0, part.at(2).toInteger(), length)) * scale);
        if (end <= left)
            continue;
        const QRect slot(option.invertedAppearance ? width - end : left, 0, end - left, bar->height());
        filled += QStyle::visualRect(direction, bar->rect(), slot);
    }
    if (!filled.isEmpty()) {
        option.progress = option.maximum;
        // Stylesheet styles can replace the painter clip while drawing a chunk.
        // Composite the themed fill through our mask after the style returns.
        const auto ratio = bar->devicePixelRatioF();
        QPixmap layer(bar->size() * ratio);
        layer.setDevicePixelRatio(ratio);
        layer.fill(Qt::transparent);
        QPainter fillPainter(&layer);
        style->drawControl(QStyle::CE_ProgressBar, &option, &fillPainter, bar);
        fillPainter.end();
        painter.save();
        painter.setClipRegion(filled);
        painter.drawPixmap(0, 0, layer);
        painter.restore();
    }
    if (labelWidth) {
        const QRect label(width, 0, labelWidth, bar->height());
        style->drawItemText(&painter, QStyle::visualRect(direction, bar->rect(), label),
                            QStyle::visualAlignment(direction, Qt::AlignRight | Qt::AlignVCenter),
                            option.palette, bar->isEnabled(), bar->text(), QPalette::WindowText);
    }
    return true;
}
