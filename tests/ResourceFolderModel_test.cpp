// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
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
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#include <QFile>
#include <QPersistentModelIndex>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include "BaseInstance.h"

#include <FileSystem.h>

#include <minecraft/mod/ModFolderModel.h>
#include <minecraft/mod/ResourceFolderModel.h>

#define EXEC_UPDATE_TASK(EXEC, VERIFY)                                                  \
    QEventLoop loop;                                                                    \
                                                                                        \
    connect(&model, &ResourceFolderModel::updateFinished, &loop, &QEventLoop::quit);    \
                                                                                        \
    QTimer expire_timer;                                                                \
    expire_timer.callOnTimeout(&loop, &QEventLoop::quit);                               \
    expire_timer.setSingleShot(true);                                                   \
    expire_timer.start(4000);                                                           \
                                                                                        \
    VERIFY(EXEC);                                                                       \
    loop.exec();                                                                        \
                                                                                        \
    QVERIFY2(expire_timer.isActive(), "Timer has expired. The update never finished."); \
    expire_timer.stop();                                                                \
                                                                                        \
    disconnect(&model, nullptr, &loop, nullptr);

class ResourceFolderModelTest : public QObject {
    Q_OBJECT

   private slots:
    // test for GH-1178 - install a folder with files to a mod list
    void test_1178()
    {
        // source
        QString source = QFINDTESTDATA("testdata/Resources/test_folder");

        // sanity check
        QVERIFY(!source.endsWith('/'));

        auto verify = [](QString path) {
            QDir target_dir(FS::PathCombine(path, "test_folder"));
            QVERIFY(target_dir.entryList().contains("pack.mcmeta"));
            QVERIFY(target_dir.entryList().contains("assets"));
        };

        // 1. test with no trailing /
        {
            QString folder = source;
            QTemporaryDir tempDir;

            QEventLoop loop;

            ModFolderModel m("mods", tempDir.path(), nullptr, true, true);

            connect(&m, &ModFolderModel::updateFinished, &loop, &QEventLoop::quit);

            QTimer expire_timer;
            expire_timer.callOnTimeout(&loop, &QEventLoop::quit);
            expire_timer.setSingleShot(true);
            expire_timer.start(4000);

            m.installResource(folder);

            loop.exec();

            QVERIFY2(expire_timer.isActive(), "Timer has expired. The update never finished.");
            expire_timer.stop();

            verify(tempDir.path());
        }

        // 2. test with trailing /
        {
            QString folder = source + '/';
            QTemporaryDir tempDir;
            QEventLoop loop;
            ModFolderModel m("mods", tempDir.path(), nullptr, true, true);

            connect(&m, &ModFolderModel::updateFinished, &loop, &QEventLoop::quit);

            QTimer expire_timer;
            expire_timer.callOnTimeout(&loop, &QEventLoop::quit);
            expire_timer.setSingleShot(true);
            expire_timer.start(4000);

            m.installResource(folder);

            loop.exec();

            QVERIFY2(expire_timer.isActive(), "Timer has expired. The update never finished.");
            expire_timer.stop();

            verify(tempDir.path());
        }
    }

    void test_addFromWatch()
    {
        QString source = QFINDTESTDATA("testdata/Resources");
        ModFolderModel model("mods", source, nullptr, false, true);

        QCOMPARE(model.size(), 0);

        EXEC_UPDATE_TASK(model.startWatching(), )

        for (auto mod : model.allMods())
            qDebug() << mod->name();

        QCOMPARE(model.size(), 4);

        model.stopWatching();
    }

    void test_removeResource()
    {
        QString folder_resource = QFINDTESTDATA("testdata/Resources/test_folder");
        QString file_mod = QFINDTESTDATA("testdata/Resources/supercoolmod.jar");

        QTemporaryDir tmp;
        ResourceFolderModel model(QDir(tmp.path()), nullptr, false, false);

        QCOMPARE(model.size(), 0);

        { EXEC_UPDATE_TASK(model.installResource(file_mod), QVERIFY) }

        QCOMPARE(model.size(), 1);
        qDebug() << "Added first mod.";

        { EXEC_UPDATE_TASK(model.startWatching(), ) }

        QCOMPARE(model.size(), 1);
        qDebug() << "Started watching the temp folder.";

        { EXEC_UPDATE_TASK(model.installResource(folder_resource), QVERIFY) }

        QCOMPARE(model.size(), 2);
        qDebug() << "Added second mod.";

        {
            EXEC_UPDATE_TASK(model.uninstallResource("supercoolmod.jar"), QVERIFY);
        }

        QCOMPARE(model.size(), 1);
        qDebug() << "Removed first mod.";

        QString mod_file_name{ model.at(0).fileinfo().fileName() };
        QVERIFY(!mod_file_name.isEmpty());

        {
            EXEC_UPDATE_TASK(model.uninstallResource(mod_file_name), QVERIFY);
        }

        QCOMPARE(model.size(), 0);
        qDebug() << "Removed second mod.";

        model.stopWatching();
    }

    void test_directRenameRepeatedRefresh()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto source = QFINDTESTDATA("testdata/Resources/supercoolmod.jar");
        QVERIFY(QFile::copy(source, tmp.filePath("Other.jar")));
        QVERIFY(QFile::copy(source, tmp.filePath("Shared.jar")));
        ResourceFolderModel model(tmp.path(), nullptr, false, false);
        { EXEC_UPDATE_TASK(model.update(), QVERIFY) }
        QCOMPARE(model.size(), 2);

        // Match the API path: enable() changes the loaded object directly. Pick
        // row zero regardless of QSet order so a stale key would hit its neighbour.
        const auto original = model.at(0).internal_id();
        const auto neighbour = model.at(1).internal_id();
        const QPersistentModelIndex other(model.index(1, 0));
        for (const bool enabled : { false, true }) {
            QVERIFY(model.at(0).enable(enabled ? EnableAction::ENABLE : EnableAction::DISABLE));
            const auto expected = enabled ? original : original + ".disabled";
            for (int pass = 0; pass < 2; ++pass) {
                { EXEC_UPDATE_TASK(model.update(), QVERIFY) }
                QCOMPARE(model.size(), 2);
                QVERIFY(other.isValid());
                QCOMPARE(model.at(other.row()).internal_id(), neighbour);
                QCOMPARE(model.at(0).internal_id(), expected);
                QCOMPARE(model.at(0).enabled(), enabled);
                QVERIFY(QFile::exists(tmp.filePath(expected)));
                QVERIFY(QFile::exists(tmp.filePath(neighbour)));
            }
        }
    }

    void test_directRenameWithNeighbourRemoved()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto source = QFINDTESTDATA("testdata/Resources/supercoolmod.jar");
        QVERIFY(QFile::copy(source, tmp.filePath("Other.jar")));
        QVERIFY(QFile::copy(source, tmp.filePath("Shared.jar")));
        ResourceFolderModel model(tmp.path(), nullptr, false, false);
        { EXEC_UPDATE_TASK(model.update(), QVERIFY) }
        QCOMPARE(model.size(), 2);

        // The renamed resource must remain addressable when a real deletion
        // shifts its row in the same scan.
        const auto original = model.at(1).internal_id();
        QVERIFY(model.at(1).enable(EnableAction::DISABLE));
        QVERIFY(QFile::remove(model.at(0).fileinfo().absoluteFilePath()));
        { EXEC_UPDATE_TASK(model.update(), QVERIFY) }
        QCOMPARE(model.size(), 1);
        QCOMPARE(model.at(0).internal_id(), original + ".disabled");
        QVERIFY(model.setResourceEnabled({ model.index(0, 0) }, EnableAction::ENABLE));
        { EXEC_UPDATE_TASK(model.update(), QVERIFY) }
        QCOMPARE(model.size(), 1);
        QCOMPARE(model.at(0).internal_id(), original);
        QVERIFY(model.at(0).enabled());
    }

    void test_enable_disable()
    {
        QString folder_resource = QFINDTESTDATA("testdata/Resources/test_folder");
        QString file_mod = QFINDTESTDATA("testdata/Resources/supercoolmod.jar");

        QTemporaryDir tmp;
        ResourceFolderModel model(tmp.path(), nullptr, false, false);

        QCOMPARE(model.size(), 0);

        {
            EXEC_UPDATE_TASK(model.installResource(folder_resource), QVERIFY)
        }
        {
            EXEC_UPDATE_TASK(model.installResource(file_mod), QVERIFY)
        }

        for (auto res : model.allResources())
            qDebug() << res->name();

        QCOMPARE(model.size(), 2);

        auto& res_1 = model.at(0).type() != ResourceType::FOLDER ? model.at(0) : model.at(1);
        auto& res_2 = model.at(0).type() == ResourceType::FOLDER ? model.at(0) : model.at(1);
        auto id_1 = res_1.internal_id();
        auto id_2 = res_2.internal_id();
        bool initial_enabled_res_2 = res_2.enabled();
        bool initial_enabled_res_1 = res_1.enabled();

        QVERIFY(res_1.type() != ResourceType::FOLDER && res_1.type() != ResourceType::UNKNOWN);
        qDebug() << "res_1 is of the correct type.";
        QVERIFY(res_1.enabled());
        qDebug() << "res_1 is initially enabled.";

        QVERIFY(res_1.enable(EnableAction::TOGGLE));

        QVERIFY(res_1.enabled() == !initial_enabled_res_1);
        qDebug() << "res_1 got successfully toggled.";

        QVERIFY(res_1.enable(EnableAction::TOGGLE));
        qDebug() << "res_1 got successfully toggled again.";

        QVERIFY(res_1.enabled() == initial_enabled_res_1);
        QVERIFY(res_1.internal_id() == id_1);
        qDebug() << "res_1 got back to its initial state.";

        QVERIFY(!res_2.enable(initial_enabled_res_2 ? EnableAction::ENABLE : EnableAction::DISABLE));
        QVERIFY(res_2.enabled() == initial_enabled_res_2);
        QVERIFY(res_2.internal_id() == id_2);
    }
};

QTEST_GUILESS_MAIN(ResourceFolderModelTest)

#include "ResourceFolderModel_test.moc"
