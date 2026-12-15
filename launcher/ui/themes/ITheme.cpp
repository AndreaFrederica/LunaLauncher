// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Tayou <git@tayou.org>
 *  Copyright (C) 2024 TheKodeToad <TheKodeToad@proton.me>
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
#include "StartupDiagnostics.h"
#include "ITheme.h"
#include <QDir>
#include <QElapsedTimer>
#ifdef Q_OS_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "Psapi.lib")
#endif
#include "Application.h"
#include "HintOverrideProxyStyle.h"
#include "ThemeStyle.h"
#include "rainbow.h"

namespace {
void logThemeMemory(const char* phase)
{
#ifdef Q_OS_WIN32
    if (!StartupDiagnostics::enabled())
        return;
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
        qInfo() << "[Startup][Memory]" << phase
                << "private MiB" << (memory.PrivateUsage / (1024 * 1024))
                << "working set MiB" << (memory.WorkingSetSize / (1024 * 1024))
                << "peak working set MiB" << (memory.PeakWorkingSetSize / (1024 * 1024));
    }
#endif
}
}

void ITheme::apply(bool)
{
    QElapsedTimer timer;
    timer.start();
    logThemeMemory("before widget theme style creation");
    APPLICATION->setStyleSheet(QString());
    QDir::setSearchPaths("theme", searchPaths());
    const auto styleName = qtTheme();
    const auto widgetFile = widgetThemeFile();
    auto* style = ThemeStyle::create(styleName, widgetFile);
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Qt style creation ms" << timer.restart() << "engine" << styleName
                << "custom style file" << !widgetFile.isEmpty();
    }
    logThemeMemory("after widget theme style creation");
    QApplication::setStyle(new HintOverrideProxyStyle(style));
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Qt style install ms" << timer.restart();
    }
    logThemeMemory("after widget theme style install");
    QApplication::setPalette(colorScheme());
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Palette apply ms" << timer.restart();
    }
    const auto stylesheet = appStyleSheet();
    APPLICATION->setStyleSheet(stylesheet);
    if (StartupDiagnostics::enabled()) {
        qInfo() << "[Startup][Theme] Stylesheet apply ms" << timer.restart() << "bytes" << stylesheet.toUtf8().size()
                << "total ms" << timer.elapsed();
    }
    logThemeMemory("after widget theme stylesheet apply");
}

QPalette ITheme::fadeInactive(QPalette in, qreal bias, QColor color)
{
    auto blend = [&in, bias, color](QPalette::ColorRole role) {
        QColor from = in.color(QPalette::Active, role);
        QColor blended = Rainbow::mix(from, color, bias);
        in.setColor(QPalette::Disabled, role, blended);
    };
    blend(QPalette::Window);
    blend(QPalette::WindowText);
    blend(QPalette::Base);
    blend(QPalette::AlternateBase);
    blend(QPalette::ToolTipBase);
    blend(QPalette::ToolTipText);
    blend(QPalette::Text);
    blend(QPalette::Button);
    blend(QPalette::ButtonText);
    blend(QPalette::BrightText);
    blend(QPalette::Link);
    blend(QPalette::Highlight);
    blend(QPalette::HighlightedText);
    return in;
}

LogColors ITheme::defaultLogColors(const QPalette& palette)
{
    LogColors result;

    const QColor& bg = palette.color(QPalette::Base);
    const QColor& fg = palette.color(QPalette::Text);

    auto blend = [bg, fg](QColor color) {
        if (Rainbow::luma(fg) > Rainbow::luma(bg)) {
            // for dark color schemes, produce a fitting color first
            color = Rainbow::tint(fg, color, 0.5);
        }
        // adapt contrast
        return Rainbow::mix(fg, color, 1);
    };

    result.background[MessageLevel::Fatal] = Qt::black;

    result.foreground[MessageLevel::Launcher] = blend(QColor("purple"));
    result.foreground[MessageLevel::Debug] = blend(QColor("green"));
    result.foreground[MessageLevel::Warning] = blend(QColor("orange"));
    result.foreground[MessageLevel::Error] = blend(QColor("red"));
    result.foreground[MessageLevel::Fatal] = blend(QColor("red"));

    return result;
}
