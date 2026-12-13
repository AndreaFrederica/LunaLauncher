# Prism 12 二次复核与补齐

范围：Luna `41c04d04b`，对照 Prism `11.0.2` → `12.0.0` → `9119acc19`。本轮不建立 Git 合并关系，不替换 Alpha 1 的二进制。原 `cases.csv` 是上一轮证据，并非本轮测试结果。

## 覆盖清单

[逐路径索引](recheck.csv) 固定了二次复核的原始抽样范围，避免改动后重新筛选而丢失记录。`check.py --release` 校验索引与报告路径。报告中的“同基线”“未改”描述相应审阅时点；后续修复以下表及专项记录为准。

- 原标为融合、但相对移植前同路径无变化或缺失的 148 项：[F/B/L/R 62 项](recheck-fblr.md)、[N/T/P 70 项](recheck-ntp.md)、[U 13 项及交叉用例](recheck-ui.md)、下方导入对话框 3 项。按首个用例分组，交叉项不重复计数。
- 另查 [保留的 61 个源码文件](recheck-retained.md)。不把 CI、品牌和打包资源计为 C++ 实现。
- `files.csv` 第一批更正 13 行：Handle、WorldTasks、FlamePackIndex、多图标委托、EditableLabel、导入对话框及纹理包平台页。纹理包沿用公共下载页，不复制第二份实现。第二批将 13 个已修改的“保留”项改为“融合”，包括 IPC、复制、导入、账号、Java 和 FTB。索引保留原决策供追溯。

## 导入确认逐文件审阅

| 路径 | 决策 |
|---|---|
| `launcher/ui/dialogs/UntrustedModsDialog.h` | Classic 对话框只接收已扫描的路径，扫描及导入决策不依赖页面生命周期。 |
| `launcher/ui/dialogs/UntrustedModsDialog.cpp` | 默认禁用继续按钮；三秒后才开放确认框，取消不写入目标实例。 |
| `launcher/ui/dialogs/UntrustedModsDialog.ui` | 说明内置文件及外部下载风险，逐项展示路径；NeoUI/MCP 使用原会话的 Cancel/Continue，携带 `untrusted-pack` 上下文，不启动 Classic 对话框。NeoUI 与 Endfield 要求等待三秒并勾选；切换请求清除授权。 |

`InstanceImportTask` 在后台解压整理时扫描 CurseForge 和 Modrinth 的覆盖目录（含 coremods、nilmods）与 Modrinth 客户端候选下载地址。未获得确认时停止。该机制不是所有格式的内容安全检测，也不对模组代码本身作安全保证。转换用任务私有临时目录，拒绝导入不删除同名相邻目录。

## 后续集成

| 模块 | 已处理内容 |
|---|---|
| 世界 | Classic 和 API 的磁盘任务、目标写入保护、重名拒绝、跨实例调度及 `worlds` 通知。NeoUI 非活动页延迟刷新。 |
| 资源 | 统一列表和详情的状态字段、Classic 多图标和 NeoUI 公共组件。平台下载页修正链接与异步结果过期问题，补高级排除项。 |
| 解析与归档 | [FTB 本地导入](recheck-ftb.md)；[版本文件](recheck-version.md)、[元数据](recheck-meta.md)、[归档读写](recheck-archive.md)及解压调用方显式处理 Result，解压失败不再继续安装。 |
| 桌面 | IPC 先校验再入队；按桌面环境统一文件大小单位，补齐分隔符不存在时的返回值；保留 Windows Rust 安装和更新入口。 |
| 身份和账号 | [实例 UUID](recheck-uuid.md) 用于新快捷方式及 [Luna API / MCP / WebUI 实例引用](uuid-api-migration.md)，保留旧 ID 与原版实例设置隔离。另见[皮肤和认证解析](recheck-auth.md)。 |
| 托管更新 | [存档冲突](recheck-saves.md) 在提交阶段同时覆盖删除和替换。修正 CurseForge 迭代器失效、Modrinth 同哈希改路径漏更新、旧清单解析失败后仍继续安装。 |

## 当前验证

- NeoUI 合约、实例变更、资源及 U01：66 项通过，含世界变更匹配、隐藏和重新激活。`vue-tsc --noEmit` 通过。
- 移植审阅基线不等于各平台运行验证。macOS、Linux 和各主题的真实联网交互仍需独立验证。

Windows x64，`pixi run install release`，开启 PCH 与测试，6 个编译任务、链接池深度 1。运行数据使用独立临时目录。

- `tests/api_import_sources.py`：本地镜像、外部备用地址、嵌套文件、MCP/Neo 接受与拒绝、托管更新拒绝后原文件和管理信息不变。
- `tests/api_sidecar_smoke.py`：27 个离线用例通过；追加 `--online --tests ApiSmoke.test_08_public_resource_catalog` 通过，共 28 个。包括损坏的离线元数据、异步复制世界、删除确认，以及实际 Modrinth 搜索、版本及下载。
- `tests/instance_export_smoke.py`：直接和后台导出、排除项、真实哈希解析及失败保留原文件均通过。
- `tests/shared_instance_smoke.py --install install-release -v`：Classic 先启动、sidecar 先启动均通过。
- 原生测试：`QT_QPA_PLATFORM=offscreen`，`pixi run meson test -C build-meson-release --suite LunaLauncher --no-rebuild --num-processes 1`，39/39 通过。皮肤导入区分缺字段、空 UUID、无纹理和损坏图像，单独复测 10/10。未运行第三方依赖自测。
- NeoUI：以 `pixi run meson compile -C build-meson-webui-release -j 1 luna-neo-ui` 构建正式宿主（含 strict 类型检查），和本轮 `install-release` 后端复制到独立目录后运行 `pixi run test-webui release`。WebView/MCP 同步、过期写入、锁和断开、主题切换、恢复、Deck 全部通过。不是安装器升级测试。
