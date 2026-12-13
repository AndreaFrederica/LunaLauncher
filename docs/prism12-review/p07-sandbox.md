# P07 / B02：Windows Sandbox 实机验证入口

2026-12-14 已在两个独立 Sandbox 中运行 `--run`，壳和完整 Compact 均通过。记录见 `p07-sandbox-shell-results.json` 与 `p07-sandbox-compact-results.json`。独立 NSIS 未运行。

## 给执行者

在升级树根目录用 Python 3.10+ 运行，需要已可用的 Windows Sandbox CLI (`wsb.exe`，支持 `start --id --config`、`exec -r System`、`stop`)。不要直接运行 guest.ps1。仅使用自己信任的本地安装文件。每轮独立运行，先等并行安装/制包结束。

```powershell
cd C:/Users/qwe17/.codex/worktrees/prism12-review/PrismLauncher
# 不带 --run 只打印预检，既不启动沙盒也不写结果
python -B docs/prism12-review/p07-sandbox.py
# 当前目录已有的 Rust 安装器壳 + 实际 Classic 主程序，不要求已有 Compact Setup
python -B docs/prism12-review/p07-sandbox.py --run
```

默认取 `installer-shell/target/release/luna-installer-shell.exe` 和 `install-release/lunalauncher.exe`，可用 `--shell <路径> --launcher <路径>` 覆盖。宿主只传两个 EXE，不传用户配置或完整安装目录。来宾把主程序制成单文件临时 ZIP，走真实 `--payload … --install --no-launch --no-add-to-path --install-dir …` 和安装副本的 `--uninstall`。不是构建新安装器，不运行 Launcher，不表示完整依赖已验证。

2026-12-14 预检：主程序 SHA-256 `ed2b77533c9e27f1ca6e55f876746701b927172c6c4fe2835dd3088c1c9e2f68`，PE `Luna Launcher / 12.0.0.0`。壳 SHA-256 `e8e34753f49b365d592f812356ab6b3983995ee671335861648be92acdb684f8`，含 `modrinth`、`11.0.2`，未发现 `12.0.0` 字节串；本地 Cargo 输出也见 `LUNA_LAUNCHER_VERSION=11.0.2`。这只是**旧壳风险**，不能由字符串推出实际注册版本。以结果 `guest.observations.displayVersion` 为准。若 P07 通过而 `brand.displayVersion=false`，请区分协议行为与版本问题；不要修改注册表来补齐证据。

### 有现成 Windows 包时另跑（不自动查找，不构建）

```powershell
# 替换为实际包路径。保留发布文件原名；Compact 同目录还需 .exe.sha256 和 windows-x64-update.json
python -B docs/prism12-review/p07-sandbox.py --compact 'D:\artifacts\LunaLauncher-Windows-x64-v12.0.0-20261214-Compact-Setup.exe' --run
python -B docs/prism12-review/p07-sandbox.py --nsis 'D:\artifacts\LunaLauncher-Setup.exe' --run
```

两种 Setup 模式均直接使用所给二进制，不注入 ZIP；可另加 `--launcher install-release/lunalauncher.exe` 要求包内主程序与指定文件逐字节一致（重新签名后哈希也会不同）。Compact 校验发布文件名、大小、SHA-256 文件、协议 1 清单、平台、架构、版本及 Neo 实际存在性。缺少旁车文件仍可测 P07，但 B02 不通过。NSIS 使用 `/S /NoShortcuts /D=…` 和安装目录中的 `uninstall.exe /S _?=…`。禁网时若安装器要求在线运行库且安装失败，保留错误，不回退为外部 ZIP 或改用宿主安装。

## 验收和结果

- 来宾使用 64 位 Windows PowerShell 和沙盒 **SYSTEM 的 HKCU**，不是宿主用户或普通交互用户。工作区含中文、空格和括号。先要求产品、卸载项、三个协议键均不存在。逐轮验证实际 `InstallDir`，`modrinth`、`curseforge`、`lunalauncher` 的 `URL Protocol` 必须存在且是空 REG_SZ，默认打开命令必须精确为 `"<目录>\lunalauncher.exe" "%1"`。
- 正常卸载要求 Modrinth 整键、产品和卸载项消失；Rust 壳还须清理另外两个自有协议。NSIS 另外两项是否残留单列在 `observations`，不把它们算作 Modrinth 的失败或通过。等待异步删除应用文件，要求 `UserData` 哨兵保留。NSIS 的 `_?=` 模式不要求自删运行中的卸载器。
- Rust 两种模式另用首次安装生成的配置位置，在来宾写入便携选项，要求 `portable.txt` 存在而不注册产品或三个协议。其余三轮分别让外部程序接管、在相同 EXE 命令增加参数、只改变产品 `InstallDir`；卸载后 Modrinth 命令和 URL 标志应保持。只校验已被接管的命令不会被卸载误删，不假设安装时会备份原处理器。NSIS 非本目录时产品键是否保留另作观察。
- B02 单独检查 PE 产品名、描述、版本，卸载列表的显示名、发布者、版本、图标、位置和静默卸载命令。壳模式还核对安装的启动器和卸载壳哈希。**shell 通过不等于完整 Compact 发布包通过**；未覆盖 Linux/macOS 包、Windows 默认应用选择、ShellExecute、Classic/Neo 窗口、签名可信性和桌面权限。
- 每次有效回传只更新 `docs/prism12-review/p07-sandbox-{shell|compact|nsis}-results.json` 中对应的一个。`summary.P07` 与 `summary.B02_windows_checks` 分开判定。查看 `guest.complete/error`、`protocol`、`brand`、`processes`、`observations` 及 `inputs.packageChecks`。退出码 0 在 **--run 模式** 才表示所选范围全部通过；未完成时不能将 false 解读为已复现产品缺陷。没有完整回传时宿主报错，不覆盖之前的结果，核对 session、时间和哈希。

## 隔离边界

宿主 Python 只读取输入、复制到唯一临时目录、调用 `wsb.exe` 和收集 JSON；不运行宿主安装器、不调用宿主注册表接口。仅 `--run` 时创建新 UUID，禁用网络、剪贴板、音视频输入、打印机重定向及 vGPU，仅映射临时只读输入和临时可写输出。脚本验证来宾固定路径、SYSTEM、会话 ID 及输入哈希，所有安装、模拟接管、注册表检查、卸载都在来宾本地目录。卸载只执行已知安装文件，绝不执行从注册表读出的命令。正常返回及执行异常均在 `finally` 按本次 UUID 停止实例，不接管已有实例。宿主强制中断时请仅检查本次打印的实例 ID，不要批量停止其他沙盒。
