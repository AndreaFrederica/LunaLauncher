// SPDX-License-Identifier: GPL-3.0-only
#include <QDir>
#include <QMainWindow>
#include <QMenu>
#include <QToolButton>
#include <QStatusBar>
#include <QFontDatabase>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>

#ifdef Q_OS_WIN
#include <share.h>
#endif
#include <QTest>

#include "DataMigrationTask.h"
#include "ui/dialogs/ProgressDialog.h"
#include "ui/dialogs/ResourceUpdateItem.h"

class ObservedProgressTask : public Task {
   public:
    QList<Task*> children;
    using Task::setProgress;
    using Task::setStatus;
    using Task::setTransferRate;
    QList<Task*> getSubTasks() const override { return children; }

   protected:
    void executeTask() override { setAbortable(true); }
};

class ProgressDialogTest : public QObject {
    Q_OBJECT

   private slots:
    void initTestCase()
    {
#ifdef Q_OS_WIN
        // The offscreen plugin has no native Windows font database.
        QFontDatabase::addApplicationFont(QDir(qEnvironmentVariable("WINDIR")).filePath("Fonts/segoeui.ttf"));
#endif
    }

    void backgroundDownloadsStayIndependent()
    {
        QMainWindow window;
        window.show();
        ObservedProgressTask first, second;
        first.start();
        second.start();
        {
            ProgressDialog a(&window), b(&window);
            a.enableBackground("Pack");
            b.enableBackground("Mod");
            a.show();
            b.show();
            a.refreshFromTask(&first);
            b.refreshFromTask(&second);
            QVERIFY(!a.isModal() && !b.isModal());
            QVERIFY(ProgressDialog::downloadsActive());
            auto* button = window.statusBar()->findChild<QToolButton*>();
            QVERIFY(button && button->menu());
            QCOMPARE(button->menu()->actions().size(), 2);
            QVERIFY(a.windowFlags().testFlag(Qt::WindowMinimizeButtonHint));
            a.showMinimized();
            QTRY_VERIFY(!a.isVisible());
            QVERIFY(b.isVisible());
            button->menu()->actions().first()->trigger();
            QVERIFY(a.isVisible());
            QSignalSpy cancelA(&a, &ProgressDialog::cancelRequested);
            QSignalSpy cancelB(&b, &ProgressDialog::cancelRequested);
            auto* cancel = b.findChild<QPushButton*>("skipButton");
            QVERIFY(cancel);
            cancel->click();
            QCOMPARE(cancelA.size(), 0);
            QCOMPARE(cancelB.size(), 1);
            QVERIFY(first.isRunning());
        }
        QVERIFY(!ProgressDialog::downloadsActive());
    }

    void sameNameUpdatesKeepTheirOwnTasks()
    {
        class Probe final : public ConcurrentTask {
            void executeTask() override { emitSucceeded(); }
        };
        QTreeWidget tree;
        tree.setColumnCount(2);
        QList<ConcurrentTask::Ptr> tasks;
        for (int i = 0; i < 4; ++i) {
            tasks.append(makeShared<Probe>());
            auto* row = new ResourceUpdateItem(&tree, i < 2 ? "Resource" : "Dependency", tasks.last(), i % 2 == 0);
            row->setText(1, QString::number(i));
        }
        tree.sortItems(1, Qt::DescendingOrder);
        QCOMPARE(ResourceUpdateItem::checkedTasks(tree), (QList<ConcurrentTask::Ptr>{ tasks[2], tasks[0] }));
        for (int i = 0; i < tree.topLevelItemCount(); ++i) {
            auto* row = tree.topLevelItem(i);
            row->setCheckState(0, row->checkState(0) == Qt::Checked ? Qt::Unchecked : Qt::Checked);
        }
        auto selected = ResourceUpdateItem::checkedTasks(tree);
        QCOMPARE(selected, (QList<ConcurrentTask::Ptr>{ tasks[3], tasks[1] }));
        tree.clear();
        QVERIFY(ResourceUpdateItem::checkedTasks(tree).isEmpty());
        for (const auto& task : selected)
            task->start();
        for (int i = 0; i < tasks.size(); ++i)
            QCOMPARE(tasks[i]->wasSuccessful(), i % 2 == 1);
    }

    void observesNestedDownloadsAlreadyInProgress()
    {
        ObservedProgressTask root, wrapper, client, metadata;
        root.children = {&wrapper};
        wrapper.children = {&client, &metadata};
        for (auto* task : {&root, &wrapper, &client, &metadata}) task->start();
        root.setStatus("Executing task 3 out of 5");
        root.setProgress(2, 5);
        client.setObjectName("FILE:https://example.invalid/minecraft-1.6.4.jar");
        client.setProgress(2 * 1024 * 1024, 5 * 1024 * 1024);
        client.setTransferRate(1024 * 1024);
        metadata.setObjectName("CACHE:https://example.invalid/net.minecraft/1.6.4.json");
        metadata.setStatus("Waiting for server response");
        metadata.setProgress(0, 0);

        ProgressDialog dialog;
        dialog.setWindowTitle("Import instance");
        dialog.showSkipButton("Abort");
        dialog.refreshFromTask(&root);
        dialog.show();
        QCoreApplication::processEvents();
        auto* status = dialog.findChild<QLabel*>("globalStatusLabel");
        QCOMPARE(status->text(), root.getStatus());
        QVERIFY(status->height() >= status->heightForWidth(status->width()));
        QCOMPARE(dialog.findChildren<SubTaskProgressBar*>().size(), 2);
        auto* area = dialog.findChild<QScrollArea*>("taskProgressScrollArea");
        QVERIFY(!area->isHidden());
        QTRY_COMPARE(area->verticalScrollBar()->maximum(), 0);
        QString labels;
        bool foundByteProgress = false, foundIndeterminateProgress = false;
        for (auto* row : dialog.findChildren<SubTaskProgressBar*>()) {
            labels += row->findChild<QLabel*>("statusLabel")->text();
            auto* bar = row->findChild<QProgressBar*>("progressBar");
            foundByteProgress |= bar->format().contains("MiB") && bar->value() > 0;
            foundIndeterminateProgress |= bar->maximum() == 0;
            if (bar->maximum() > 0) QVERIFY(bar->text().endsWith("(40%)"));
        }
        QVERIFY(labels.contains("minecraft-1.6.4.jar"));
        QVERIFY(labels.contains("1.6.4.json"));
        QVERIFY(labels.contains("Waiting for server response"));
        QVERIFY(foundByteProgress);
        QVERIFY(foundIndeterminateProgress);
        QCOMPARE(dialog.findChild<QProgressBar*>("globalProgressBar")->text(), QString("40%"));
        QVERIFY(dialog.findChild<QLabel*>("globalSpeedValueLabel")->text().contains("MiB/s"));
        dialog.refreshFromTask(&root);
        QCOMPARE(dialog.findChildren<SubTaskProgressBar*>().size(), 2);
        const auto screenshot = qEnvironmentVariable("LUNA_PROGRESS_TEST_SCREENSHOT");
        if (!screenshot.isEmpty()) QVERIFY(dialog.grab().save(screenshot));
    }

    void followsConversionAndRetiresDownloadRows()
    {
        ObservedProgressTask root, download, conversion;
        root.children = {&download};
        root.start();
        download.setObjectName("FILE:https://example.invalid/old.jar");
        download.start();
        conversion.start();
        ProgressDialog dialog;
        dialog.refreshFromTask(&root);
        QCOMPARE(dialog.getTask(), &root);
        QCOMPARE(dialog.findChildren<SubTaskProgressBar*>().size(), 1);
        QVERIFY(dialog.findChild<SubTaskProgressBar*>()->findChild<QLabel*>("statusLabel")->text().contains("old.jar"));
        TaskStepProgress step;
        step.label = "Copying instance content";
        step.progressUnit = "bytes";
        step.update(4LL * 1024 * 1024 * 1024, 8LL * 1024 * 1024 * 1024);
        conversion.propagateStepProgress(step);
        conversion.setProgress(step.current, step.total);
        dialog.refreshFromTask(&conversion);
        QCOMPARE(dialog.getTask(), &conversion);
        QCOMPARE(dialog.findChildren<SubTaskProgressBar*>().size(), 1);
        QVERIFY(!dialog.findChild<SubTaskProgressBar*>()->findChild<QLabel*>("statusLabel")->text().contains("old.jar"));
        QVERIFY(dialog.findChild<QWidget*>("globalSpeedWidget")->isHidden());
        auto* bar = dialog.findChild<QProgressBar*>("globalProgressBar");
        QVERIFY(bar->value() > 0);
        QVERIFY(qAbs(double(bar->value()) / bar->maximum() - 0.5) < 0.001);
        QCOMPARE(bar->text(), QString("50%"));
        ObservedProgressTask next;
        next.start();
        dialog.refreshFromTask(&next);
        QCOMPARE(dialog.findChildren<SubTaskProgressBar*>().size(), 0);
        QVERIFY(dialog.findChild<QWidget*>("globalSpeedWidget")->isHidden());
    }

    void cancellationDelegatesOnceAndStaysDisabledDuringCleanup()
    {
        ObservedProgressTask task, cleanup;
        task.start();
        cleanup.start();
        ProgressDialog dialog;
        dialog.showSkipButton("Abort");
        dialog.refreshFromTask(&task);
        QSignalSpy cancel(&dialog, &ProgressDialog::cancelRequested);
        auto* button = dialog.findChild<QPushButton*>("skipButton");
        QVERIFY(button->isEnabled());
        button->click();
        QCOMPARE(cancel.count(), 1);
        QVERIFY(task.isRunning()); // LauncherApi owns cancellation and cleanup.
        dialog.refreshFromTask(&task);
        dialog.refreshFromTask(&cleanup);
        QVERIFY(!button->isEnabled());
        button->click();
        QCOMPARE(cancel.count(), 1);
    }

    void cancelsStartupMigrationAndAllowsRetry()
    {
        QTemporaryDir source, target;
        QVERIFY(source.isValid() && target.isValid());
        const QString legacy = "prismlauncher.cfg", config = "lunalauncher.cfg";
        QFile original(source.filePath(legacy));
        QVERIFY(original.open(QIODevice::WriteOnly));
        QCOMPARE(original.write("settings"), 8);
        original.close();

        QSemaphore scanning, resume;
        bool pause = true;
        DataMigrationTask task(source.path(), target.path(), [&](const QString&) {
            if (pause) {
                scanning.release();
                resume.tryAcquire(1, 5000);
            }
            return true;
        }, legacy, config);
        ProgressDialog dialog;
        dialog.showSkipButton("Cancel");
        QTimer poll;
        connect(&poll, &QTimer::timeout, &dialog, [&] {
            if (scanning.tryAcquire()) {
                auto* button = dialog.findChild<QPushButton*>("skipButton");
                button->click();
                resume.release();
                poll.stop();
            }
        });
        poll.start(1);
        QCOMPARE(dialog.execWithTask(&task), int(QDialog::Rejected));
        QCOMPARE(task.getState(), Task::State::AbortedByUser);
        QVERIFY(QDir(target.path()).isEmpty());
        QVERIFY(original.exists());

        pause = false;
        task.start();
        QTRY_VERIFY(task.isFinished());
        QVERIFY2(task.wasSuccessful(), qPrintable(task.failReason()));
        QFile copy(target.filePath(config));
        QVERIFY(copy.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), QByteArray("settings"));
        QVERIFY(!QFileInfo::exists(target.filePath(legacy)));
    }

    void migrationConflictRollsBackPublishedFiles()
    {
        QTemporaryDir source, target;
        QVERIFY(source.isValid() && target.isValid());
        auto write = [](const QString& path, const QByteArray& value) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(value) == value.size();
        };
        QVERIFY(write(source.filePath("a.jar"), "a"));
        QVERIFY(QDir(source.path()).mkdir("z-dir"));
        QVERIFY(write(source.filePath("z-dir/mod.jar"), "new"));
        QVERIFY(write(target.filePath("z-dir"), "existing"));
        DataMigrationTask task(source.path(), target.path(), {});
        task.start();
        QTRY_VERIFY(task.isFinished());
        QCOMPARE(task.getState(), Task::State::Failed);
        QVERIFY(task.failReason().contains("z-dir"));
        QCOMPARE(QDir(target.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList{"z-dir"});
        QFile preserved(target.filePath("z-dir"));
        QVERIFY(preserved.open(QIODevice::ReadOnly));
        QCOMPARE(preserved.readAll(), QByteArray("existing"));
        preserved.close();
        QVERIFY(preserved.remove());
        task.start();
        QTRY_VERIFY(task.isFinished());
        QVERIFY2(task.wasSuccessful(), qPrintable(task.failReason()));
        QVERIFY(QFileInfo::exists(target.filePath("a.jar")));
    }

#ifdef Q_OS_WIN
    void lockedSourceReportsPathAndRetryPreservesActiveLog()
    {
        QTemporaryDir source, target;
        QVERIFY(source.isValid() && target.isValid());
        const QString legacy = "prismlauncher.cfg", config = "lunalauncher.cfg";
        const QString log = "logs/LunaLauncher-0.log";
        for (const auto& dir : { source.path(), target.path() }) {
            QVERIFY(QDir(dir).mkdir("logs"));
            QFile file(QDir(dir).filePath(log));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write(dir == target.path() ? "active" : "old") > 0);
        }
        const auto path = source.filePath(legacy);
        std::unique_ptr<FILE, decltype(&fclose)> locked(_wfsopen(path.toStdWString().c_str(), L"wb", _SH_DENYRW), &fclose);
        QVERIFY(locked);
        DataMigrationTask task(source.path(), target.path(), {}, legacy, config);
        task.start();
        QTRY_VERIFY(task.isFinished());
        QCOMPARE(task.getState(), Task::State::Failed);
        QVERIFY2(task.failReason().contains(path), qPrintable(task.failReason()));
        QVERIFY(!QFileInfo::exists(target.filePath(config)));

        locked.reset();
        task.start();
        QTRY_VERIFY(task.isFinished());
        QVERIFY2(task.wasSuccessful(), qPrintable(task.failReason()));
        QVERIFY(QFileInfo::exists(target.filePath(config)));
        QFile activeLog(target.filePath(log));
        QVERIFY(activeLog.open(QIODevice::ReadOnly));
        QCOMPARE(activeLog.readAll(), QByteArray("active"));
    }
#endif

    void clearsDestroyedTaskAndCanObserveNextPhase()
    {
        ProgressDialog dialog;
        dialog.showSkipButton("Abort");
        {
            ObservedProgressTask task;
            task.start();
            dialog.refreshFromTask(&task);
            QCOMPARE(dialog.getTask(), &task);
        }
        QVERIFY(!dialog.getTask());
        QVERIFY(!dialog.findChild<QPushButton*>("skipButton")->isEnabled());
        ObservedProgressTask next;
        next.start();
        dialog.refreshFromTask(&next);
        QCOMPARE(dialog.getTask(), &next);
        QVERIFY(dialog.findChild<QPushButton*>("skipButton")->isEnabled());
    }

    void unknownTotalsAndRestartedStepsRemainVisible()
    {
        ProgressDialog dialog;
        TaskStepProgress step;
        step.label = "Downloading metadata";
        step.total = 0;
        dialog.changeStepProgress(step);
        auto* row = dialog.findChild<SubTaskProgressBar*>();
        QVERIFY(row);
        QCOMPARE(row->findChild<QProgressBar*>("progressBar")->maximum(), 0);
        step.state = TaskStepState::Succeeded;
        dialog.changeStepProgress(step);
        QVERIFY(row->isHidden());
        step.state = TaskStepState::Running;
        dialog.changeStepProgress(step);
        QVERIFY(!row->isHidden());
    }
};

QTEST_MAIN(ProgressDialogTest)
#include "ProgressDialog_test.moc"
