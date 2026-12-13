#pragma once

#include <QIcon>
#include <QList>
#include <QObject>
#include <QSize>
#include <QStyledItemDelegate>

class QModelIndex;
class QStyleOptionViewItem;

/// Item delegate allowing DecorationRole to be provided as a QList<MultiDecorationItemDelegate::Icon>.
class MultiDecorationItemDelegate : public QStyledItemDelegate {
    Q_OBJECT
   public:
    using QStyledItemDelegate::QStyledItemDelegate;

    struct Icon {
        QIcon icon;
        QSize size;
    };

    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override;

   protected:
    virtual void addLeadingIcons(QList<Icon>&, const QModelIndex&) const {}
};

Q_DECLARE_METATYPE(QList<MultiDecorationItemDelegate::Icon>);
