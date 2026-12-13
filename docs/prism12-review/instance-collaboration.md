# Classic、NeoUI 与 Agent 的实例协作

默认允许多个会话同时编辑同一实例。Classic 与后台服务共用 C++ 实例模型。先启动哪一端都可以。后来的客户端连接同一数据目录的宿主，各自维护订阅和任务权限。

## 开发接入清单

- [x] [C++ 协作服务](../../launcher/api/InstanceCollaboration.cpp) 监听实例模型，按实例 ID 和字段记录版本。添加新写操作时检查 `fieldsFor`、操作目标、同步与异步入口以及 Classic 中直接修改模型的路径。
- [x] [NeoUI 客户端](../../neo-ui/src/client/instance-changes.ts) 在同一客户端中按需共享订阅。过滤旧会话、重复事件，丢事件或重连时重新读取快照。最后一个消费者离开后取消订阅。
- [x] [NeoUI 共用运行时](../../neo-ui/src/common/runtime/launcher-runtime.ts) 向主题提供 `useInstanceRefresh` 和 `useInstanceEditorChanges`。页面提供实例 ID、关心的字段、读取和应用结果的方法。切换实例或关闭页面后丢弃迟到的结果。
- [x] 编辑器通过 `useInstanceDraft` 提供实例 ID、是否有改动、放弃改动方法和当前值快照。对象需返回可比较的快照。刷新请求期间继续输入的内容会保留。通用设置表单可复用 `useSettingsDraft`。
- [x] [共用窗口入口](../../neo-ui/src/NeoRoot.vue) 显示冲突提示。主窗口选择实例后按 `Ctrl+Shift+L`，核对实例名称和 ID，再选择独占编辑或释放锁。断线后不自动重新加锁。

## Agent 使用顺序

1. 用 `instance.changes.subscribe` 建立订阅，保存返回的订阅 ID、会话 ID 和版本。用 `instance.info` 或 `settings.get` 等读取实际要编辑的数据。
2. 接收 `launcher/stream` 或通过 `event.poll` 读取事件。`instance.changed` 只指示哪些字段失效。版本跳号时重新获取快照，结束时调用 `event.unsubscribe`。
3. `stale_write` 表示已读字段有新版本。保留草稿，重新读取并核对后提交。`instance_busy` 表示有冲突操作进行中。`instance_locked` 表示其他会话持锁。避免自动重放被拒绝的写入。
4. 仅在需要独占时调用 `instance.lock.acquire`、`instance.lock.status`、`instance.lock.release`。锁随会话断开而释放。Classic 的部分模态写操作会在执行期间临时获取保护。
5. 非所有者可观察任务公开进度，不能代答或取消。宿主重启后历史任务只保留公开字段。

## 范围与验证

版本保护依赖会话先读后写，主要覆盖名称、分组、备注、图标、组件和实例设置。资源目录与运行状态以刷新和操作冲突检查为主。协作锁仅约束接入的启动器操作，外部工具仍可直接修改磁盘。不同窗口不会自动合并两份未保存文本。

在仓库根目录执行以下离线检查。共享宿主用例创建临时数据目录，以无界面模式验证两种启动顺序。Vue 测试使用可控的 IPC 传输，不能验证各主题实际绘制效果。

```powershell
python -B tests/shared_instance_smoke.py -v --install install-release
python -B tests/api_sidecar_smoke.py --exe install-release/lunalauncher-cli.exe
node --test neo-ui/tests/client-contract.test.mjs neo-ui/tests/instance-changes.test.mjs
```

### Windows 安装版复测（2026-12-14）

`pixi run install-webui release` 完成后，使用同一 `install-webui-release` 中的程序复测：

- `pixi run test-webui release`：真实 WebView 通过注入的共用客户端接收独立 MCP 进程的改名事件，列表自动更新；拒绝旧值写入，显式刷新后回写并由 MCP 读回。MCP 持锁时拒绝 WebView 修改备注，断开后允许写入。重启后 Luna Deck 显示修改后的实例名。
- `python -B tests/shared_instance_smoke.py --install install-webui-release -v`：Classic 先启动、后台先启动均通过。
- `python -B tests/api_sidecar_smoke.py --exe install-webui-release/lunalauncher-cli.exe`：27 项通过，1 项跳过。

桌面用例验证外部 Web UI 与共用客户端，未逐一验证内置主题的双窗口交互。
