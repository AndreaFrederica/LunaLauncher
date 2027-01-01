// SPDX-License-Identifier: GPL-3.0-only
/*
 *  LunaLauncher - Minecraft Launcher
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
 */

#include "ui/pages/global/LunaDownloadPage.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QVBoxLayout>

#include "Application.h"
#include "BuildConfig.h"
#include "net/LunaDownloadLibrary.h"
#include "minecraft/LibraryDownloadPatches.h"
#include "settings/SettingsObject.h"
#include "ui/pages/global/APIPage.h"

LunaDownloadPage::LunaDownloadPage(QWidget* parent) : QWidget(parent)
{
    auto root = new QVBoxLayout(this);

    auto general = new QGroupBox(tr("Download Engine"), this);
    auto generalLayout = new QFormLayout(general);
    m_enabled = new QCheckBox(tr("Use Luna.Download for direct file downloads"), general);
    m_fallbackToQt = new QCheckBox(tr("Fall back to the built-in downloader when Luna.Download is unavailable"), general);
    m_curseForgeModrinthFallback = new QCheckBox(tr("CF 下载失败时尝试同文件的 Modrinth 地址"), general);
    m_curseForgeModrinthFallback->setToolTip(tr("仅在 SHA-1 和文件大小都匹配时启用，默认关闭。"));
    m_status = new QLabel(general);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setWordWrap(true);

    generalLayout->addRow(m_enabled);
    generalLayout->addRow(m_fallbackToQt);
    generalLayout->addRow(m_curseForgeModrinthFallback);
    generalLayout->addRow(tr("Status:"), m_status);
    root->addWidget(general);

    auto transfers = new QGroupBox(tr("Transfer Options"), this);
    auto transfersLayout = new QFormLayout(transfers);
    m_smartConcurrency = new QCheckBox(tr("智能并发上限"), transfers);
    auto smartHint = new QLabel(tr("仅适用于 Luna.Download 下载：小文件（≤256 KiB）优先，总并发最多 32；大文件及大小未知文件最多 8。关闭后恢复手动上限。"), transfers);
    smartHint->setWordWrap(true);
    transfersLayout->addRow(m_smartConcurrency);
    transfersLayout->addRow(smartHint);
    m_SkipRangeProbe = new QCheckBox(tr("已知大小时跳过 Range 探测（直接整文件 GET）"), transfers);
    m_sharedResources = new QCheckBox(tr("共享资源库（校验后从全局 Mod 目录复制）"), transfers);
    transfersLayout->addRow(m_SkipRangeProbe);
    transfersLayout->addRow(m_sharedResources);
    m_SingleSmallFiles = new QCheckBox(tr("小文件强制单连接（≤ 4 MiB）"), transfers);
    transfersLayout->addRow(m_SingleSmallFiles);
    m_slowTakeover = new QCheckBox(tr("自动接管慢速分片"), transfers);
    m_slowTakeover->setToolTip(tr("连续 10 秒低于阈值时尝试接管，15 秒无数据时重连当前分片。"));
    transfersLayout->addRow(m_slowTakeover);
    m_slowKiB = new QSpinBox(transfers);
    m_slowKiB->setRange(1, 1024);
    m_slowKiB->setSuffix(" KiB/s");
    transfersLayout->addRow(tr("分片低速阈值："), m_slowKiB);
    connect(m_slowTakeover, &QCheckBox::toggled, m_slowKiB, &QSpinBox::setEnabled);
    m_threadLimit = new QSpinBox(transfers);
    m_threadLimit->setRange(1, 64);
    m_threadLimit->setToolTip(tr("所有 Luna.Download 下载任务共享的文件并发上限；仅在关闭智能并发时生效。"));
    connect(m_smartConcurrency, &QCheckBox::toggled, m_threadLimit, &QWidget::setDisabled);
    m_chunkLimit = new QSpinBox(transfers);
    m_chunkLimit->setRange(1, 16);
    m_chunkLimit->setToolTip(tr("每个大文件的分段连接上限。小文件或不支持 Range 的服务器使用单连接；独立于同时下载文件数。"));
    m_speedLimit = new QSpinBox(transfers);
    m_speedLimit->setRange(0, 1000000);
    m_speedLimit->setSuffix(tr(" KB/s"));
    m_speedLimit->setSpecialValueText(tr("Unlimited"));

    transfersLayout->addRow(tr("手动文件并发上限："), m_threadLimit);
    transfersLayout->addRow(tr("单文件分段连接数："), m_chunkLimit);
    transfersLayout->addRow(tr("Speed limit:"), m_speedLimit);
    m_cacheArtifacts = new QCheckBox(tr("保留下载文件副本（模组 JAR / 整合包，默认关闭）"), transfers);
    m_cacheArtifacts->setToolTip(tr("关闭时使用临时下载文件，退出时清理；不影响实例内的模组、游戏依赖和已安装 Java。已有下载副本需手动清理。"));
    transfersLayout->addRow(m_cacheArtifacts);
    root->addWidget(transfers);

    auto patches = new QGroupBox(tr("库下载兼容补丁"), this);
    auto patchesLayout = new QVBoxLayout(patches);
    m_libraryPatches = new QCheckBox(tr("启用库下载补丁（默认关闭；适用于所有下载引擎）"), patches);
    patchesLayout->addWidget(m_libraryPatches);
    auto patchHint = new QLabel(tr("包内有效文件优先。缺少文件时按规则替换地址，或在原地址失败后尝试备选地址；保留原校验值。用户覆盖按规则 ID 替换基础规则，保存后下次任务生效。"), patches);
    patchHint->setWordWrap(true);
    patchesLayout->addWidget(patchHint);
    m_patchStatus = new QPlainTextEdit(patches);
    m_patchStatus->setReadOnly(true);
    m_patchStatus->setMaximumHeight(130);
    patchesLayout->addWidget(m_patchStatus);
    auto patchButtons = new QHBoxLayout();
    for (const auto overlay : {false, true}) {
        auto button = new QPushButton(overlay ? tr("打开用户覆盖文件") : tr("打开基础文件"), patches);
        patchButtons->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, overlay] {
            QString error;
            if (!LibraryDownloadPatches::openFile(overlay, error)) QMessageBox::warning(this, tr("库下载补丁"), error);
            refreshPatches();
        });
    }
    auto reloadPatches = new QPushButton(tr("重新加载"), patches);
    patchButtons->addWidget(reloadPatches);
    connect(reloadPatches, &QPushButton::clicked, this, &LunaDownloadPage::refreshPatches);
    patchesLayout->addLayout(patchButtons);
    root->addWidget(patches);
    root->addStretch();
    refreshPatches();

    // Engine status
    if (!BuildConfig.LUNA_DOWNLOAD_ENABLED) {
        m_status->setText(tr("Not built in (build_luna_download=false)."));
    } else if (LunaDownloadLibrary::instance().isLoaded() || LunaDownloadLibrary::instance().load()) {
        m_status->setText(tr("Luna.Download library loaded."));
    } else {
        m_status->setText(tr("Luna.Download library not found: %1").arg(LunaDownloadLibrary::instance().errorString()));
    }

    connect(m_enabled, &QCheckBox::toggled, this, [this](bool enabled) {
        if (!m_container)
            return;
        auto* apiPage = dynamic_cast<APIPage*>(m_container->getPage("apis"));
        if (apiPage) {
            apiPage->setLunaDownloadEnabled(enabled);
        }
    });

    loadSettings();
}

void LunaDownloadPage::setEnabledFromBackend(bool enabled)
{
    const QSignalBlocker blocker(m_enabled);
    m_enabled->setChecked(enabled);
}

bool LunaDownloadPage::apply()
{
    applySettings();

    // Apply transfer limits to the engine immediately.
    if (LunaDownloadLibrary::instance().isLoaded()) {
        LunaDownloadLibrary::instance().setThreadLimit(APPLICATION->settings()->get("LunaDownloadThreadLimit").toInt());
        LunaDownloadLibrary::instance().setChunkLimit(APPLICATION->settings()->get("LunaDownloadChunkLimit").toInt());
        LunaDownloadLibrary::instance().setSmartConcurrency(APPLICATION->settings()->get("LunaDownloadSmartConcurrency").toBool());
        LunaDownloadLibrary::instance().setSpeedLimit(
            static_cast<qint64>(APPLICATION->settings()->get("LunaDownloadSpeedLimitKBps").toInt()) * 1024);
    }
    return true;
}

void LunaDownloadPage::loadSettings()
{
    auto s = APPLICATION->settings();
    m_enabled->setChecked(s->get("DownloadBackend").toInt() == 2);
    m_fallbackToQt->setChecked(s->get("LunaDownloadFallbackToQt").toBool());
    m_curseForgeModrinthFallback->setChecked(s->get("CurseForgeModrinthFallback").toBool());
    m_threadLimit->setValue(s->get("LunaDownloadThreadLimit").toInt());
    m_chunkLimit->setValue(s->get("LunaDownloadChunkLimit").toInt());
    m_cacheArtifacts->setChecked(s->get("CacheDownloadArtifacts").toBool());
    m_SkipRangeProbe->setChecked(s->get("LunaDownloadSkipRangeProbe").toBool());
    m_sharedResources->setChecked(s->get("SharedResourceLibrary").toBool());
    m_SingleSmallFiles->setChecked(s->get("LunaDownloadSingleSmallFiles").toBool());
    m_slowTakeover->setChecked(s->get("LunaDownloadSlowTakeover").toBool());
    m_slowKiB->setValue(s->get("LunaDownloadSlowKiB").toInt());
    m_slowKiB->setEnabled(m_slowTakeover->isChecked());
    m_smartConcurrency->setChecked(s->get("LunaDownloadSmartConcurrency").toBool());
    m_libraryPatches->setChecked(s->get("LibraryDownloadPatchesEnabled").toBool());
    m_threadLimit->setDisabled(m_smartConcurrency->isChecked());
    m_speedLimit->setValue(s->get("LunaDownloadSpeedLimitKBps").toInt());
}

void LunaDownloadPage::applySettings()
{
    auto s = APPLICATION->settings();
    const int backend = s->get("DownloadBackend").toInt();
    if (m_enabled->isChecked()) {
        s->set("DownloadBackend", 2);
    } else if (backend == 2) {
        s->set("DownloadBackend", 0);
    }
    s->set("LunaDownloadFallbackToQt", m_fallbackToQt->isChecked());
    s->set("CurseForgeModrinthFallback", m_curseForgeModrinthFallback->isChecked());
    s->set("LunaDownloadThreadLimit", m_threadLimit->value());
    s->set("LunaDownloadChunkLimit", m_chunkLimit->value());
    s->set("CacheDownloadArtifacts", m_cacheArtifacts->isChecked());
    s->set("LunaDownloadSkipRangeProbe", m_SkipRangeProbe->isChecked());
    s->set("SharedResourceLibrary", m_sharedResources->isChecked());
    s->set("LunaDownloadSingleSmallFiles", m_SingleSmallFiles->isChecked());
    s->set("LunaDownloadSlowTakeover", m_slowTakeover->isChecked());
    s->set("LunaDownloadSlowKiB", m_slowKiB->value());
    s->set("LunaDownloadSmartConcurrency", m_smartConcurrency->isChecked());
    s->set("LibraryDownloadPatchesEnabled", m_libraryPatches->isChecked());
    s->set("LunaDownloadSpeedLimitKBps", m_speedLimit->value());
}

void LunaDownloadPage::refreshPatches()
{
    const auto config = LibraryDownloadPatches::current();
    auto text = tr("基础文件：%1\n用户覆盖：%2\n合并后的规则：%3 条").arg(LibraryDownloadPatches::basePath(), LibraryDownloadPatches::overlayPath()).arg(config.rules.size());
    if (!config.errors.isEmpty()) text += '\n' + config.errors.join('\n');
    m_patchStatus->setPlainText(text);
}
