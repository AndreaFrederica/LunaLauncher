# Windows 12.0.0-20261213 验证

在 Prism 12 审阅树运行，旧版为 cb2a6215d 的独立安装。Classic 使用 LUNA_BUILD_TESTING=true，Neo 使用 LUNA_USE_PCH=true。Meson Ninja link_pool 深度 1。两套安装运行 --version 均返回 12.0.0-20261213，旧版 11.0.2-20261213。

- `pixi run install release` 和 `pixi run install-webui release` 成功。`pixi run meson test -C build-meson-release --suite LunaLauncher --no-rebuild` 38 通过，旧版 36 通过。未包含第三方项目测试。
- `runtime-new.json` 16 组通过。Sidecar 跳过一项公网测试。
- `test_SnapshotKeepsActiveFilesAndFullCounts` 7 层代理，展示 96 行，完整 130 项，128 成功、1 运行和 1 等待。`test_SnapshotInactiveIsNotFinishedAndCyclesAreSafe` 与 `observesNestedDownloadsAlreadyInProgress` 两版均通过。`node --test neo-ui/tests/task-progress.test.mjs` 10 项通过，含别名去重。Classic 两行场景增加滚动条最大值为零的断言。修复前旧版及新版截图均裁切第二行，修复后 `build-meson-release/t02-fixed.png` 全部可见。
- `pixi run installer-shell-test` 共 28 项通过，`pixi run installer-shell-build` 生成 release 工具。`tests/windows_update_smoke.py` 使用真实旧启动器、Neo 安装的新版启动器与 DLL 生成临时便携 SFX，包含世界文件和自定义配置。此测试的载荷只包含更新事务所需的子集。

## 实际输出

```text
PASS: external assets, API/events, pending-login guard, manager, live switching and backend continuity
PASS: persisted selection and graceful exit with manager open
PASS: recovery from data/missing (override=None)
PASS: recovery from data/broken (override=None)
PASS: recovery from data/probe-a (override=builtin)
PASS: Luna Deck cards, launch failure/retry, console subscription, filtering, settings and switching
PASS: real NeoUI bridge update response, native exit and CLI cleanup
PASS: discovered a custom-named legacy Setup from the previous backup and updated both EXEs
PASS: standalone auto-discovery and repair, explicit upgrade, downgrade rejection, and version validation
PASS: locked external Setup rolls back both entries and update succeeds after unlock
PASS: real SFX update, Unicode portable path, manifest/hash, UI choice, data preservation, corrupt payload rejection, executable failure rollback
```

## SHA-256

```text
cf52851e23210b5ba07560cfcaac0b46df835710c2e50b074c7942fcf3460150  install-release/lunalauncher.exe
ed0ab7fe7fa2fbf7b8f4be1fbd45ce391424522a37002f08c8abfb640a77f03d  install-release/lunalauncher-cli.exe
bfdcf673ae8fcf5e76bc6220e123ddef9f6f1f97d72bbadc0855f998ae291cb0  install-webui-release/lunalauncher.exe
2e7746863c5a3b245e27d6052e1ae12aadbd70c00cdc0340a1dfe57cbe70ea50  install-webui-release/lunalauncher-cli.exe
1d76011452b7032d04263a77eaceca5747a8bb911d6223923c2f7317a4ad7a8a  install-webui-release/luna-neo-ui.exe
515325aef050da284a84c48782b8e8dae455bf7284a9eda850738584ea59424f  install-webui-release/PCL.Download.dll
5d2715172facd7f19e212518a6311b78823477620874f7010f94914a9b61cc5a  ../../luna11-base/PrismLauncher/install-release/lunalauncher.exe
e8e34753f49b365d592f812356ab6b3983995ee671335861648be92acdb684f8  installer-shell/target/release/luna-installer-shell.exe
9cbea50510bdf7bcff0ae9cf130eee0ca16d3a4e8e0ad203ec684fc46b14fe56  installer-shell/target/release/assemble-sfx.exe
```
