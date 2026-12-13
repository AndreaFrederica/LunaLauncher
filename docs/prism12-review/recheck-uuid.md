# 实例 UUID 与快捷方式复核

基准：`9119acc19`。保留 Luna `BaseInstance::id()`、多目录同名别名、原版 stableId 和分组语义。API 及 WebUI 的后续迁移见 [UUID 实例引用](uuid-api-migration.md)。新增 `BaseInstance::uuid()` 作为独立启动身份，不是账号、玩家或单次启动 UUID。

## 身份与查找

- `InstanceList.cpp` 只在模型加入实例及启动查找附近接入。先移除失效实例，再检查已加载的所有目录及本次加入的配置。UUID 使用上游 `QUuid::Id128` 形式；兼容带连字符的值。无效、全零或缺失时生成，保存失败不发布临时 UUID。未加入模型的临时对象不主动迁移配置。
- `INISettingsObject` 在 `instance.cfg` 保存 `uuid`；`JSONSettingsObject` 在每个 `versions/<版本>/luna.settings.json` 的 `settings.uuid` 保存，不向共享游戏根目录写实例身份。都不注册为可批量导入、导出或重置的普通偏好。已有实例首次补写身份保留原快捷方式记录。
- `Application.cpp` 冷启动、单实例 IPC 启动和显示实例窗口使用 `getInstanceByIdOrUuid()`，显式 `uuid:` 严格查 UUID；无前缀时先查完整旧 ID，再查 UUID。和上游不同，`getInstanceById()` 仍仅查 ID，避免影响按 ID 操作的删除、移动、更新和分组。`ShortcutUtils.cpp` 新快捷方式写 `--launch <uuid>`；不可持久化或 UUID 不能唯一指回本实例时写旧 ID。既有快捷方式不重写，按旧 ID 启动仍要求该 ID 存在。

## 生命周期

| 操作 | 行为 |
| --- | --- |
| 移动、改目录名 | 配置随目录移动，保留 UUID。Store move 不重置身份。 |
| 复制、MultiMC/Prism 导入 | `InstanceCopyTask.cpp`、`InstanceImportTask.cpp::processMultiMC`、`LauncherApiStores.cpp` 的 copy 在暂存配置生成新 UUID 并移除来源 `shortcuts`；失败不发布副本。其他新建流程无 UUID 时由模型补写。 |
| 覆盖更新 | 现有 `InstanceOverlay::apply` 跳过目标 `instance.cfg`，`publishUpdate` 不复制身份；未改 overlay 提交段。 |
| 手工复制 | 已加载原件优先，后发现的独立副本换 UUID。多个离线副本同时首次出现且无已知原件时，不按扫描顺序猜测；保留磁盘数据、告警、停用歧义 UUID 和继承的快捷方式管理，仍可按各自 ID 启动。移走冲突副本或仅清除副本配置的 `uuid` 和 `shortcuts` 后重新加载模型。重复指向同一规范配置路径时不为别名改写原件。 |
| 导出 | `ExportToZipTask` 由桌面与 API 实例 ZIP、Flame、Modrinth 导出显式启用过滤。归档内根 `instance.cfg` 的 General 身份字段和 `luna.settings.json` 的 `settings.uuid`、`settings.shortcuts` 不随包分发。保留其他配置及 provenance；不改源文件，不改变通用 ZIP 或世界备份默认行为。 |

## 验证与限制

- 扩展现有 `tests/classic/CommitIdentity.inc` 的 `ClassicWorkflowTest::committedInstanceIdentity`：旧 ID 与新 UUID 查找、持久化、现场复制与离线冲突、暂存重置、overlay 保留、INI/JSON 归档脱敏、跨目录移动改名、两个原版共享配置档独立身份。
- 原生身份用例、Store 复制与移动及导入导出已通过，见 [Windows 集成验证](uuid-api-migration.md)。实际桌面快捷方式在冷启动和已有进程下的转发、只读目录降级仍需手工验证。
- UUID 唯一性检查限本次可见实例，不能推断离线目录的原件归属。目录 ID 与 UUID 文本完全相同时旧 ID 优先。旧 ID 快捷方式不会自动迁移，移动后可能需要重建；图标路径也未做迁移。
