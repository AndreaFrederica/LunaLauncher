# Windows 本地验证 · 2026-12-14

最终包为 `LunaLauncher-Windows-x64-v12.0.0-20261214-Compact-Setup.exe`，大小 74,034,009 字节。SHA-256 为 `3d3283b8871f6219fde7f772a8c4e58b6c65ca6322fe831bf67da2b4d05b3d1b`。本地目录为 `build-meson-release/compact12/`。本次未向远端发布或提交。

## 构建和串行链接

使用 Pixi、Meson 和 Ninja 构建。`scripts/pixi_meson.py` 配置 `backend_max_links=1`。普通和响应文件两类测试链接共用同一个深度为 1 的池。Classic 与 Neo 各自有独立 Ninja 进程，分开构建。编译可用四个作业，测试执行使用 `--no-rebuild -j 1`。不同的 Ninja 实例之间没有全局互斥锁。

`python -B docs/prism12-review/check-links.py build-meson-release build-meson-release/final-install.log` 核对 39 个测试目标，16 个普通链接和 23 个响应文件链接。最终增量构建触发 35 次测试链接。`final-links.csv` 按本次构建输出逐条匹配起止毫秒，零重叠。未重建的四个目标也经过规则检查。

## 分层证据

- `final-suite.txt` 记录 39/39 个原生测试，`complete-classic.txt` 是其中 Classic 工作流单独复跑的明细，333 项通过，零失败、零跳过。`runtime-new.json` 的安装副本 16 组全部通过。两个统计口径不相加。
- `complete-classic.txt` 和 `final-dpi.csv` 覆盖常规、外观、工具、模组、世界和截图六页。每页使用两种布局宽度、六档 Qt 离屏缩放、默认与扩展文字及 `u02-zh_CN.ts` 的 12 条中文测试译文。三种图标主题切换。共 378 张原图保留在 `build-meson-release/scale-rc/`。未覆盖全量线上翻译、多屏移动或全部第三方主题。早期最小 Kvantum 预览样本仍有两版共有的不可读区域。
- `final-u01.txt` 记录 33 项主题逻辑断言，涵盖进度、筛选、继承重置和加载器。`windows-final.txt` 包含真实 Neo WebView 桥接、切换、Deck 和失败恢复，以及 5 项客户端契约。`verify-artifact.py` 比较 Neo 构建暂存目录与 475 个源文件。发布版的全套主题没有逐一进行人工桌面点击。Cleanroom 和 Outlands 使用离线组件安装、识别、Java 配置及部署版实例列表回读，未进入游戏世界。
- `l01-after.json`、`p01-extra.json` 和 `p01-fixed.json` 分别记录隔离多库回归、修复前的错误提交和修复后 13 组整合包安装回归。远端服务主要使用合成响应。`t03-new.json` 记录首帧、增量、慢游标、分页和重连。两个独立 LauncherApi 会话可以分别订阅，Classic 继续只接受一个活动的传输连接。
- `compact12.json` 对照旧版 11.0.2 副本，真实解包、升级、修复后回读合成便携实例、内存值与存档标记。`windows-final.txt` 另含交接、退出、破损载荷、冲突、回滚和重试。`p07-sandbox-compact-results.json` 验证完整包真实安装、身份和协议归属。`p07-peer.json` 在隔离的 Classic 副本测试冷启动和已有进程接收 URL，使用本地 HTTP 代理并关闭副本更新器。未变更宿主机协议默认值。
- `b02-files.csv` 和 `b02-results.json` 检查 Windows、Linux、macOS 的品牌、版本和产物命名。Linux 原生库探测另见 `l07.md`。未运行完整 Linux 或 macOS 打包、独立 NSIS 安装或公网认证和下载。

## 行为决定和限制

- 同名下载使用任务身份。跨库重名实例保留既有 ID，冲突项使用持久化的路径派生别名。物理移动目录后不承诺别名恒定。导入和复制返回本任务提交的实例 ID。
- 托管更新对原实例执行身份和运行状态复查。保留实例配置，单独写回托管字段。覆盖路径拒绝链接及 Windows UNC 等无法安全处理的目标。故障恢复受阻时保留备份，不承诺断电恢复。模板不会写穿目标硬链接。
- 主窗口的账户回调随窗口销毁断开。重新认证要求同一档案。`account.skin.install` 保留本地路径并增加网址和用户名，三选一。原生下载 DLL 与启动器配套更新，不支持混装旧 ABI。
- 打包日志包含 Windows 命令行长度提示。最终安装、四个关键二进制的哈希、实际启动和 Sandbox 检查均通过，提示仍保留在本地构建日志中。
