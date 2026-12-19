#include <QTest>
#include "api/LauncherApiSupport.h"
#include "cli/CliInteraction.h"
#include <QThread>
#include <QTimer>

#include <tasks/ConcurrentTask.h>
#include <tasks/MultipleOptionsTask.h>
#include <tasks/SequentialTask.h>
#include <tasks/Task.h>
#include <tasks/TaskProgressSnapshot.h>
#include "net/TransferDiagnostics.h"
#include <net/NetJob.h>

#include <array>

/* Does nothing. Only used for testing. */
class BasicTask : public Task {
    Q_OBJECT

    friend class TaskTest;

   public:
    BasicTask(bool show_debug_log = true) : Task(show_debug_log) {}

   private:
    void executeTask() override { emitSucceeded(); }
};

/* Does nothing. Only used for testing. */
class BasicTask_MultiStep : public Task {
    Q_OBJECT

    friend class TaskTest;

   private:
    auto isMultiStep() const -> bool override { return true; }

    void executeTask() override {}
};

class BigConcurrentTask : public ConcurrentTask {
    Q_OBJECT

    void executeNextSubTask() override
    {
        // This is here only to help fill the stack a bit more quickly (if there's an issue, of course :^))
        // Each tasks thus adds 1024 * 4 bytes to the stack, at the very least.
        [[maybe_unused]] volatile std::array<uint32_t, 1024> some_data_on_the_stack{};

        ConcurrentTask::executeNextSubTask();
    }
};

class BigConcurrentTaskThread : public QThread {
    Q_OBJECT

    QTimer m_deadline;
    void run() override
    {
        BigConcurrentTask big_task;
        m_deadline.setInterval(10000);

        // NOTE: Arbitrary value that manages to trigger a problem when there is one.
        //       Considering each tasks, in a problematic state, adds 1024 * 4 bytes to the stack,
        //       this number is enough to fill up 16 MiB of stack, more than enough to cause a problem.
        static const unsigned s_num_tasks = 1 << 12;
        for (unsigned i = 0; i < s_num_tasks; i++) {
            auto sub_task = makeShared<BasicTask>(false);
            big_task.addTask(sub_task);
        }

        connect(&big_task, &Task::finished, this, &QThread::quit);
        connect(&m_deadline, &QTimer::timeout, this, [this] {
            passed_the_deadline = true;
            quit();
        });

        if (thread() != QThread::currentThread()) {
            QMetaObject::invokeMethod(this, &BigConcurrentTaskThread::start_timer, Qt::QueuedConnection);
        }
        big_task.run();

        exec();
    }
    void start_timer() { m_deadline.start(); }

   public:
    bool passed_the_deadline = false;
};

class PendingDownloadTask : public Task {
   public:
    PendingDownloadTask() { setObjectName("FILE:https://example.test/tiny.ogg"); setProgress(0, -1); }
    void executeTask() override {}
    void fail() { emitFailed("test failure"); }
};

class FailedBatchTask : public Task {
   public:
    void executeTask() override { emitFailed("batch failed"); }
};

class TaskTreeProxy : public Task {
   public:
    Task* child = nullptr;
    QList<Task*> getSubTasks() const override { return child ? QList<Task*>{ child } : QList<Task*>{}; }
    void executeTask() override {}
};

class TaskTest : public QObject {
    Q_OBJECT

   private slots:
    void test_apiNestedCompletion()
    {
        LauncherApi api;
        CliInteraction interaction(true, false);
        PendingDownloadTask parent;
        parent.start();
        api.trackTask(&parent);
        QString error;
        BasicTask immediate;
        QVERIFY(ApiSupport::wait(api, &immediate, interaction, error));
        QCOMPARE(api.currentTask(), &parent);
        {
            PendingDownloadTask nested;
            nested.start();
            bool targeted = false;
            QTimer::singleShot(0, &nested, [&] {
                targeted = api.currentTask() == &nested;
                nested.fail();
            });
            QVERIFY(!ApiSupport::wait(api, &nested, interaction, error));
            QVERIFY(targeted);
            QCOMPARE(error, QStringLiteral("test failure"));
        }
        QVERIFY(!api.latestTaskSnapshot().value("running").toBool(true));
        QCOMPARE(api.currentTask(), &parent);
        auto* detached = new PendingDownloadTask;
        detached->deleteLater();
        QVERIFY(!ApiSupport::wait(api, detached, interaction, error));
        QCOMPARE(api.currentTask(), &parent);
        parent.fail();
        QVERIFY(!api.currentTask());
    }

    void test_terminalSignalOrder()
    {
        class Probe : public Task {
           public:
            bool canAbort() const override { return true; }
            void executeTask() override {}
            using Task::emitFailed;
            using Task::emitSucceeded;
            using Task::setTransferRate;
        } task;
        QStringList events;
        connect(&task, &Task::started, this, [&] {
            QVERIFY(task.failReason().isEmpty());
            events << "start";
        });
        connect(&task, &Task::transferRate, this, [&](qint64 rate) { events << QString::number(rate); });
        connect(&task, &Task::succeeded, this, [&] { events << "success"; });
        connect(&task, &Task::failed, this, [&] { events << "failure"; });
        connect(&task, &Task::aborted, this, [&] { events << "cancel"; });
        connect(&task, &Task::finished, this, [&] { events << "finish"; });
        QVERIFY(task.abort());
        QVERIFY(events.isEmpty());
        QVERIFY(!task.isFinished());
        for (int speed : { 0, 42 }) {
            for (const QString outcome : { "cancel", "failure", "success" }) {
                events.clear();
                task.start();
                task.setTransferRate(speed);
                if (outcome == "cancel")
                    QVERIFY(task.abort());
                else if (outcome == "failure")
                    task.emitFailed("first attempt");
                else
                    task.emitSucceeded();
                QStringList expected{ "start" };
                if (speed)
                    expected << "42" << "0";
                expected << outcome << "finish";
                QCOMPARE(events, expected);
                QVERIFY(task.isFinished());
                QCOMPARE(task.getTransferRate(), 0);
                QCOMPARE(task.wasSuccessful(), outcome == "success");
                QCOMPARE(task.failReason().isEmpty(), outcome == "success");
            }
        }
    }

    void test_cancelBeforeAndAfterDispatch()
    {
        class Probe final : public Task {
           public:
            int starts = 0;
            int aborts = 0;
            void executeTask() override { ++starts; }
            bool canAbort() const override { return true; }
            bool abort() override { ++aborts; return true; }
            using Task::emitAborted;
        };
        enum Phase { Queued, Dispatching, Active };
        for (auto phase : { Queued, Dispatching, Active }) {
            ConcurrentTask parent("cancel", 1);
            auto first = makeShared<Probe>();
            auto second = makeShared<Probe>();
            parent.addTask(first);
            parent.addTask(second);
            QStringList events;
            connect(&parent, &Task::aborted, this, [&] { events << "cancel"; });
            connect(&parent, &Task::finished, this, [&] { events << "finished"; });
            connect(&parent, &Task::failed, this, [&] { events << "failed"; });
            connect(&parent, &Task::succeeded, this, [&] { events << "success"; });
            if (phase == Dispatching) {
                connect(&parent, &Task::stepProgress, this, [&] { QVERIFY(parent.abort()); }, Qt::SingleShotConnection);
            }
            parent.start();
            if (phase == Queued) {
                QVERIFY(parent.abort());
            } else if (phase == Active) {
                QTRY_COMPARE(first->starts, 1);
                QVERIFY(parent.abort());
                QVERIFY(parent.isRunning());
                QVERIFY(events.isEmpty());
                first->emitAborted();
            }
            QTRY_VERIFY(parent.isFinished());
            QCoreApplication::processEvents();
            QCOMPARE(events, (QStringList{ "cancel", "finished" }));
            QCOMPARE(first->starts, int(phase == Active));
            QCOMPARE(first->aborts, int(phase == Active));
            QCOMPARE(second->starts, 0);
            QCOMPARE(second->aborts, 0);
        }
    }

    void test_FailedNonRequestInNetJobIsNotCastToRequest()
    {
        NetJob job("batch failure", shared_qobject_ptr<QNetworkAccessManager>());
        job.setAskRetry(false);
        job.addTask(makeShared<FailedBatchTask>());
        job.start();
        QTRY_VERIFY(job.isFinished());
        QVERIFY(!job.wasSuccessful());
        QVERIFY(job.getFailedActions().isEmpty());
        QVERIFY(job.getFailedFiles().isEmpty());
    }

    void test_TransferCounters()
    {
        Net::TransferDiagnostics counters;
        QVERIFY(counters.snapshot().isEmpty());
        QCOMPARE(counters.record(".NET", "batch", 3), 3);
        QCOMPARE(counters.record(".NET", "batch", 2), 5);
        QCOMPARE(counters.record("Qt", ".NET-stall"), 1);
        QCOMPARE(counters.snapshot().size(), 2);
        QCOMPARE(counters.snapshot().first().toObject().value("count").toInt(), 5);
    }

    void test_SnapshotKeepsActiveFilesAndFullCounts()
    {
        ConcurrentTask downloads("assets", 1);
        for (int i = 0; i < 128; ++i) downloads.addTask(makeShared<BasicTask>(false));
        auto active = makeShared<PendingDownloadTask>();
        downloads.addTask(active);
        downloads.addTask(makeShared<PendingDownloadTask>());
        downloads.start();
        QTRY_VERIFY(active->isRunning());
        active->setProgress(20, 80); // Small files are still bytes, never a heuristic.
        active->setTransferRate(10);
        active->setProperty("transfer", QJsonObject{ { "engine", ".NET" }, { "route", "file" }, { "activeChunks", 2 } });
        std::array<TaskTreeProxy, 7> proxies;
        for (int i = 0; i < 6; ++i) proxies[i].child = &proxies[i + 1];
        proxies.back().child = &downloads;
        auto snapshot = TaskProgressSnapshot::snapshot(&proxies.front());
        const auto rows = snapshot.value("children").toArray();
        QCOMPARE(rows.size(), 96);
        const auto transfer = rows.first().toObject().value("transfer").toObject();
        QCOMPARE(transfer.value("engine").toString(), QString(".NET"));
        QCOMPARE(transfer.value("activeChunks").toInt(), 2);
        QVERIFY(!rows.first().toObject().contains("showDownloadEngine"));
        QVERIFY(snapshot.value("summary").toObject().value("activeEngines").toObject().isEmpty());
        const auto shown = TaskProgressSnapshot::snapshot(&proxies.front(), 1, true);
        QVERIFY(shown.value("children").toArray().first().toObject().value("showDownloadEngine").toBool());
        QCOMPARE(shown.value("summary").toObject().value("activeEngines").toObject().value(".NET").toInt(), 1);
        QVERIFY(snapshot.value("childrenTruncated").toBool());
        QCOMPARE(rows.first().toObject().value("id").toString(), active->getUid().toString(QUuid::WithoutBraces));
        QCOMPARE(rows.first().toObject().value("progressUnit").toString(), QString("bytes"));
        const auto summary = snapshot.value("summary").toObject();
        QCOMPARE(summary.value("total").toInt(), 130);
        QCOMPARE(summary.value("succeeded").toInt(), 128);
        QCOMPARE(summary.value("running").toInt(), 1);
        QCOMPARE(summary.value("waiting").toInt(), 1);
        QCOMPARE(summary.value("currentBytes").toInt(), 20);
        QCOMPARE(summary.value("totalBytes").toInt(), 80);
        QCOMPARE(summary.value("unknownByteTotals").toInt(), 1);
        const auto downloadSummary = summary.value("downloads").toObject();
        QCOMPARE(downloadSummary.value("total").toInt(), 2);
        QCOMPARE(downloadSummary.value("succeeded").toInt(), 0);
        QCOMPARE(downloadSummary.value("running").toInt(), 1);
        QCOMPARE(downloadSummary.value("waiting").toInt(), 1);
        active->fail();
        bool found = false;
        for (const auto& step : downloads.getStepProgress()) {
            if (step->uid != active->getUid()) continue;
            found = true;
            QCOMPARE(step->state, TaskStepState::Failed);
            QCOMPARE(step->transferRate, 0);
        }
        QVERIFY(found);
    }

    void test_SnapshotInactiveIsNotFinishedAndCyclesAreSafe()
    {
        PendingDownloadTask queued;
        TaskTreeProxy root;
        root.child = &queued;
        const auto row = TaskProgressSnapshot::snapshot(&root).value("children").toArray().first().toObject();
        QCOMPARE(row.value("state").toString(), QString("waiting"));
        QVERIFY(!row.value("finished").toBool());
        root.child = &root;
        QVERIFY(TaskProgressSnapshot::snapshot(&root).value("children").toArray().isEmpty());
    }

    void test_SetStatus_NoMultiStep()
    {
        BasicTask t;
        QString status{ "test status" };

        t.setStatus(status);

        QCOMPARE(t.getStatus(), status);
        QCOMPARE(t.getStepProgress().isEmpty(), TaskStepProgressList{}.isEmpty());
    }

    void test_SetStatus_MultiStep()
    {
        BasicTask_MultiStep t;
        QString status{ "test status" };

        t.setStatus(status);

        QCOMPARE(t.getStatus(), status);
        // Even though it is multi step, it does not override the getStepStatus method,
        // so it should remain the same.
        QCOMPARE(t.getStepProgress().isEmpty(), TaskStepProgressList{}.isEmpty());
    }

    void test_SetProgress()
    {
        BasicTask t;
        int current = 42;
        int total = 207;

        t.setProgress(current, total);

        QCOMPARE(t.getProgress(), current);
        QCOMPARE(t.getTotalProgress(), total);
    }

    void test_basicRun()
    {
        BasicTask t;
        connect(&t, &Task::finished, &t,
                [&t] { QVERIFY2(t.wasSuccessful(), "Task finished but was not successful when it should have been."); });
        t.start();

        QVERIFY2(QTest::qWaitFor([&t]() { return t.isFinished(); }, 1000), "Task didn't finish as it should.");
    }

    void test_basicConcurrentRun()
    {
        auto t1 = makeShared<BasicTask>();
        auto t2 = makeShared<BasicTask>();
        auto t3 = makeShared<BasicTask>();

        ConcurrentTask t;

        t.addTask(t1);
        t.addTask(t2);
        t.addTask(t3);

        connect(&t, &Task::finished, &t, [&t, &t1, &t2, &t3] {
            QVERIFY2(t.wasSuccessful(), "Task finished but was not successful when it should have been.");
            QVERIFY(t1->wasSuccessful());
            QVERIFY(t2->wasSuccessful());
            QVERIFY(t3->wasSuccessful());
        });

        t.start();
        QVERIFY2(QTest::qWaitFor([&t]() { return t.isFinished(); }, 1000), "Task didn't finish as it should.");
    }

    // Tests if starting new tasks after the 6 initial ones is working
    void test_moreConcurrentRun()
    {
        auto t1 = makeShared<BasicTask>();
        auto t2 = makeShared<BasicTask>();
        auto t3 = makeShared<BasicTask>();
        auto t4 = makeShared<BasicTask>();
        auto t5 = makeShared<BasicTask>();
        auto t6 = makeShared<BasicTask>();
        auto t7 = makeShared<BasicTask>();
        auto t8 = makeShared<BasicTask>();
        auto t9 = makeShared<BasicTask>();

        ConcurrentTask t;

        t.addTask(t1);
        t.addTask(t2);
        t.addTask(t3);
        t.addTask(t4);
        t.addTask(t5);
        t.addTask(t6);
        t.addTask(t7);
        t.addTask(t8);
        t.addTask(t9);

        connect(&t, &Task::finished, &t, [&t, &t1, &t2, &t3, &t4, &t5, &t6, &t7, &t8, &t9] {
            QVERIFY2(t.wasSuccessful(), "Task finished but was not successful when it should have been.");
            QVERIFY(t1->wasSuccessful());
            QVERIFY(t2->wasSuccessful());
            QVERIFY(t3->wasSuccessful());
            QVERIFY(t4->wasSuccessful());
            QVERIFY(t5->wasSuccessful());
            QVERIFY(t6->wasSuccessful());
            QVERIFY(t7->wasSuccessful());
            QVERIFY(t8->wasSuccessful());
            QVERIFY(t9->wasSuccessful());
        });

        t.start();
        QVERIFY2(QTest::qWaitFor([&t]() { return t.isFinished(); }, 1000), "Task didn't finish as it should.");
    }

    void test_basicSequentialRun()
    {
        auto t1 = makeShared<BasicTask>();
        auto t2 = makeShared<BasicTask>();
        auto t3 = makeShared<BasicTask>();

        SequentialTask t;

        t.addTask(t1);
        t.addTask(t2);
        t.addTask(t3);

        connect(&t, &Task::finished, &t, [&t, &t1, &t2, &t3] {
            QVERIFY2(t.wasSuccessful(), "Task finished but was not successful when it should have been.");
            QVERIFY(t1->wasSuccessful());
            QVERIFY(t2->wasSuccessful());
            QVERIFY(t3->wasSuccessful());
        });

        t.start();
        QVERIFY2(QTest::qWaitFor([&t]() { return t.isFinished(); }, 1000), "Task didn't finish as it should.");
    }

    void test_basicMultipleOptionsRun()
    {
        auto t1 = makeShared<BasicTask>();
        auto t2 = makeShared<BasicTask>();
        auto t3 = makeShared<BasicTask>();

        MultipleOptionsTask t;

        t.addTask(t1);
        t.addTask(t2);
        t.addTask(t3);

        connect(&t, &Task::finished, &t, [&t, &t1, &t2, &t3] {
            QVERIFY2(t.wasSuccessful(), "Task finished but was not successful when it should have been.");
            QVERIFY(t1->wasSuccessful());
            QVERIFY(!t2->wasSuccessful());
            QVERIFY(!t3->wasSuccessful());
        });

        t.start();
        QVERIFY2(QTest::qWaitFor([&t]() { return t.isFinished(); }, 1000), "Task didn't finish as it should.");
    }

    void test_stackOverflowInConcurrentTask()
    {
        BigConcurrentTaskThread thread;

        thread.start();

        QVERIFY2(QTest::qWaitFor([&thread] { return thread.isFinished(); }, 15000), "Thread didn't finish as it should.");

        QVERIFY(!thread.passed_the_deadline);
    }
};

QTEST_GUILESS_MAIN(TaskTest)

#include "Task_test.moc"
