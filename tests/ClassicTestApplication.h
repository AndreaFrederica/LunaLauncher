// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "Application.h"
#include "cli/McpServer.h"
#include "ui/themes/ThemeManager.h"
#include "ui/themes/AppearanceService.h"
#include <QTemporaryDir>
#include <QTest>

template<typename Test>
int runClassicTest(int argc, char** argv, const QTemporaryDir& profile, const QString& original)
{
    int result = 2;
    {
        QByteArrayList arguments{ QByteArray(argv[0]), "--dir", profile.path().toUtf8(), "--mcp" };
        QList<char*> pointers;
        for (auto& value : arguments)
            pointers.append(value.data());
        pointers.append(nullptr);
        int count = arguments.size();
        Q_INIT_RESOURCE(pe_colored);
        Q_INIT_RESOURCE(pe_dark);
        Q_INIT_RESOURCE(pe_light);
        Q_INIT_RESOURCE(pe_blue);
        Q_INIT_RESOURCE(breeze_dark);
        Q_INIT_RESOURCE(breeze_light);
        Q_INIT_RESOURCE(kde);
        Q_INIT_RESOURCE(OSX);
        Q_INIT_RESOURCE(iOS);
        Q_INIT_RESOURCE(flat);
        Q_INIT_RESOURCE(flat_white);
        Q_INIT_RESOURCE(backgrounds);
        Q_INIT_RESOURCE(multimc);
        Application app(count, pointers.data());
        if (app.status() != Application::Initialized)
            return 2;
        // Do not start a transport in this native widget test harness.
        for (auto server : app.findChildren<McpServer*>())
            delete server;
        app.themeManager()->appearance()->initialize();
        Test test;
        result = QTest::qExec(&test, argc, argv);
    }
    QDir::setCurrent(original);
    return result;
}
