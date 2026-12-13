# Luna API、MCP 与 WebUI 的实例引用

## 调用约定

从 `instance.list`、`instance.info`、`instance.get` 返回的实例取 **`reference`**，原样传给 `instance`、`sourceInstance`、`targetInstance`。不要自行从显示名生成、拼接路径或在失败时改用 `id` 重试。

| 字段 | 原生 API / MCP | NeoUI / 注入的 WebUI 客户端 |
| --- | --- | --- |
| `id` | 原目录 ID 或 Store 别名，不变 | 操作、选中项、路由和缓存的主键，即 `reference` |
| `legacyId` | 使用 `id` | 保存原生 `id`，用于迁移旧偏好和展示 |
| `uuid` | 可持久化且唯一的 32 位十六进制身份，否则空串 | 同左，与账号、玩家、启动和任务 UUID 无关 |
| `reference` | `uuid:<uuid>`；无法发布 UUID 时为原 ID | 同左；旧后端未提供时仍可使用原 `id` |

```js
const { data: instances } = await luna.execute('instance.list');
const row = instances.find(item => item.id === selectedKey);
if (row) await luna.execute('instance.info', { instance: row.reference || row.id });
```

显式 `uuid:` 只接受紧凑或标准连字符格式。格式错误、零值、歧义、已删除时不回退到托管名、显示名或同名目录。裸 UUID 仅用于兼容，完整旧 ID 优先；支持名称的老接口才继续按名称查找。持久化及复制、导入、移动规则见 [实例身份层](recheck-uuid.md)。没有稳定 UUID 的实例仍受旧 ID 重用的限制。

## 迁移清单

- [x] 原生模型和各 API 域共用 `InstanceObject`；精确 ID 接口使用 `getInstanceByIdOrUuid`。创建、复制、图标批次、Store 转移携带新引用。TUI 选择实例传 `reference`，CLI 纯文本列表保留原列。MCP 发现接口提示使用 `reference`。
- [x] 协作锁、字段版本和调度按同一实例引用归并，默认不主动加独占锁。Classic 保持旧 ID 通知；跨端事件补 `instanceReference`。任务保留 `instanceId`、`createdInstanceId` 并附对应的 `instanceReference`、`createdInstanceReference`。不从历史记录推断当前目录的所有者。
- [x] 资源更新计划绑定检查时的实例和引用，应用阶段也检查写锁。世界跨实例复制分别绑定源和目标。同步配置保留旧 `instanceId(s)`，新增 `instanceReference(s)`；已保存的显式引用失效后不改用旧 ID。
- [x] 共用客户端归一化列表、详情、图标、批量请求、异步任务和事件。选中项、排序、独立窗口、资源刷新、崩溃诊断按实例引用关联。磁盘路径仍来自 `root`、`gameRoot`、`paths` 或专门的目录 API。

第三方 WebUI 若使用 `luna.execute` 并依赖 `id` 等于目录名，须迁移至 `legacyId` 或路径接口；自行使用原生传输的客户端仍可读旧 `id`。不自动改写离线目录和无法解析的旧偏好。

## Windows 集成验证（2026-12-14）

- Pixi / Meson release，`link_pool` 深度 1；`LunaLauncher` 测试套件单进程 39/39。NeoUI 严格类型检查、Quasar、注入桥、Rust release 构建通过。Node 客户端、变更订阅、资源、确认对话框及跨主题测试共 73/73。
- `api_migration_smoke.py` 11/11：真实进程重启后目录改名、UUID 跨实例复制世界、同目录删除重建后拒绝旧引用、设置与资源写入、同步配置升级。`external_instance_store_smoke.py` 5/5：Store 复制生成新身份、移动保留原身份。
- `api_sidecar_smoke.py --online` 28/28，`shared_instance_smoke.py` 3/3，`api_import_sources.py` 和 `instance_export_smoke.py` 通过。
- `pixi run test-webui release` 在独立安装副本通过：WebView 按 UUID 操作、MCP 按旧 ID 操作，双向改名、过期写入保护、锁与断连释放、切换与恢复、Luna Deck。未验证所有主题的每个手工操作、安装器升级及非 Windows 平台。
