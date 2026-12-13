#include "MultiDecorationItemDelegate.h"

#include <QApplication>
#include <QPainter>
#include <QStyle>
#include <QWidget>
#include <utility>

void MultiDecorationItemDelegate::initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const
{
    QStyledItemDelegate::initStyleOption(option, index);
    const auto decoration = index.data(Qt::DecorationRole);
    if (decoration.metaType() != QMetaType::fromType<QList<Icon>>())
        return;  // Preserve ordinary Qt decorations, including the version lock.

    auto icons = decoration.value<QList<Icon>>();
    addLeadingIcons(icons, index);
    if (icons.isEmpty()) {
        option->features &= ~QStyleOptionViewItem::HasDecoration;
        return;
    }

    // Let the style lay out the composed icon alongside text and checkboxes.
    const auto* widget = option->widget;
    const auto* style = widget ? widget->style() : QApplication::style();
    const int spacing = (style->pixelMetric(QStyle::PM_FocusFrameHMargin, option, widget) + 1) * 2;
    QSize extent(0, 0);
    for (const auto& entry : std::as_const(icons)) {
        if (extent.width())
            extent.rwidth() += spacing;
        extent.rwidth() += entry.size.width();
        extent.setHeight(qMax(extent.height(), entry.size.height()));
    }
    option->features |= QStyleOptionViewItem::HasDecoration;
    option->decorationSize = extent;
    if (icons.size() == 1) {
        option->icon = icons.first().icon;
        return;
    }

    const auto ratio = widget ? widget->devicePixelRatioF() : qApp->devicePixelRatio();
    QPixmap strip(extent * ratio);
    strip.setDevicePixelRatio(ratio);
    strip.fill(Qt::transparent);
    QPainter painter(&strip);
    const QRect bounds(QPoint(), extent);
    int x = 0;
    for (const auto& [icon, size] : std::as_const(icons)) {
        const QRect slot(QPoint(x, (extent.height() - size.height()) / 2), size);
        icon.paint(&painter, QStyle::visualRect(option->direction, bounds, slot));
        x += size.width() + spacing;
    }
    painter.end();
    option->icon = QIcon(strip);
}
