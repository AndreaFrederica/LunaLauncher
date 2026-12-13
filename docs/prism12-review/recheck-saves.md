# 托管整合包更新：存档保护复核

分支 `luna12-integration`。仅检查工作树源码，未构建、未运行测试、未提交。

## 原因和处理

旧实现只在 `scheduleToDelete()` 决定是否把旧存档文件加入删除列表。`InstanceOverlay::apply()` 随后独立枚举 staging，仍会备份并替换同名文件，也可能向原世界混入新区域文件。现在把删除候选和新文件合并后，在第一次备份之前统一执行保护。

| 本次更新的情况 | 处理 |
|---|---|
| 目标世界不存在 | 正常新增，仍执行原始路径、文件类型、链接及事务检查 |
| 世界存在，用户选保留、关闭提示、没有可用交互或没有有效选择 | 跳过这个世界的全部操作：不删除、不替换、不向里面添加文件 |
| 用户明确授权某个世界 | 仅该世界恢复正常 Overlay 语义，替换包提供的文件、删除已列入旧清单的文件；不清空整个目录 |
| 新包只带同名世界，旧删除列表为空 | 同样检查冲突，不依赖旧清单触发提示 |
| 只删除旧世界文件，新包不提供该世界 | 同样检查冲突，默认保留 |
| 提示后出现其他世界 | 提交重新检查，未授权的已有世界仍保留 |
| 其他配置或模组 | 原有更新与回滚逻辑不变；保留一个世界不等于取消整次更新 |

## 实现边界

- `launcher/InstanceCreationTask.cpp`、`.h`：保留已有的路径、链接、目录和 `.disabled` 配对检查。`scheduleToDelete()` 仅收集候选，不在旧清单枚举阶段提前作全局决定。
- `launcher/InstanceList.cpp`：`InstanceStaging` 启动时记录发起交互；子任务成功后、首次进入提交和 watcher 锁之前，按世界去重询问。API 只走同一 `UserInteraction::select`，索引 0 保留、1 明确授权，其他值不授权。交互上下文不一致时不借用其他会话、不转 GUI。检测到 API 整体取消时清理 staging 并发出 aborted。Classic 无 API 交互且有可用窗口时才显示默认 No 的确认框。
- `launcher/InstanceTask.h`：许可集合属于已绑定目标的 `Update`，使用精确的实例相对路径。每次重新确认先清空；同一次提交重试不重复询问。没有全局开关、没有持久化许可，也不把信任整合包、确认升级视为存档授权。
- `launcher/InstanceOverlay.h`：识别 `minecraft/saves/`、`.minecraft/saves/`、`saves/` 下的一级条目，以整个世界为保护单位。提示只浅查世界入口；最终提交依据实际计划和当前磁盘状态重新判断，不依赖提示扫描完整性。未提供许可的三参数调用默认保护。不同根目录不互授权限。本次不改变游戏根目录选择、不合并两套根目录、不处理其他导入格式直接写盘或其他历史 GUI 提示。仍沿用 Overlay 要求调用方排除并发写入的前提，非崩溃恢复机制。

## 专用测试（已编写，未运行）

`tests/classic/Overlay.inc` 接入已有 `ClassicWorkflowTest::overlayReplacesOnlyFilesAndKeepsStaging`，不改测试注册或构建文件。

1. `checkSaveProtection`：三种目录布局、重复删除项、纯删除、同名替换、旧世界新增 region、仅允许一个世界、新世界、提示后出现的世界、普通配置和下次更新不继承许可。
2. `checkSaveInteraction`：真实 `wrapInstanceTask` → 提交路径，注入测试 `UserInteraction`。分别选择保留、允许、无回答，断言新世界不询问；再覆盖嵌套会话隔离和整个 API 请求取消。该测试并非实际 MCP/Neo 端到端验证。

静态核对：相关文件 `git diff --check` 无空白错误。未修改 `InstanceImportTask`、`api_import_sources.py`、`OverrideUtils.cpp` 或 API 实现。新增文件仅本报告。
