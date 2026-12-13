// SPDX-License-Identifier: GPL-3.0-only
void ClassicWorkflowTest::committedInstanceIdentity()
{
    OverlayFixture::Tree t;
    QVERIFY(t.init());
    InstanceList model(APPLICATION->settings(), t.dest);
    model.loadList();
    struct Pending final : InstanceTask {
        void executeTask() override {}
    } first, second;
    first.setName("Twin");
    second.setName("Twin");
    for (const auto& path : { t.stage, t.outside })
        QVERIFY(t.put(path + "/instance.cfg", "[General]\nInstanceType=OneSix\nname=Twin\n"));
    QVERIFY(!model.commitStagedInstance(t.stage, first, {}, first, QString()));
    QVERIFY(first.committedInstanceId().isEmpty());
    QVERIFY(model.commitStagedInstance(t.outside, second, {}, second));
    QVERIFY(model.commitStagedInstance(t.stage, first, {}, first));
    model.loadList();
    QCOMPARE(first.committedInstanceId(), QString("Twin(1)"));
    QCOMPARE(second.committedInstanceId(), QString("Twin"));
    QVERIFY(model.getInstanceById(first.committedInstanceId()));
    QVERIFY(model.getInstanceById(second.committedInstanceId()));
}
