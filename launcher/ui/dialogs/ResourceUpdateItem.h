// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QTreeWidget>
#include "tasks/ConcurrentTask.h"

// Display names can collide across providers, versions and dependencies.
class ResourceUpdateItem final : public QTreeWidgetItem {
   public:
    ResourceUpdateItem(QTreeWidget* tree, const QString& name, const ConcurrentTask::Ptr& task, bool enabled)
        : QTreeWidgetItem(tree), m_task(task)
    {
        setText(0, name);
        setCheckState(0, enabled ? Qt::Checked : Qt::Unchecked);
    }

    static QList<ConcurrentTask::Ptr> checkedTasks(const QTreeWidget& tree)
    {
        QList<ConcurrentTask::Ptr> tasks;
        for (int i = 0; i < tree.topLevelItemCount(); ++i) {
            auto* row = dynamic_cast<const ResourceUpdateItem*>(tree.topLevelItem(i));
            if (row && row->checkState(0) == Qt::Checked && row->m_task)
                tasks.append(row->m_task);
        }
        return tasks;
    }

   private:
    ConcurrentTask::Ptr m_task;
};
