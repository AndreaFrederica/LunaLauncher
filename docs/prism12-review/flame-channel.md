# P05 · CurseForge 发布通道与防降级

## 2026-12-14 回归

`tests/classic/FlameChannel.inc` 共 14 项通过。API 和 Classic 都先过滤不属于当前项目的回包，新增 other-project 通过。 见 `classic-l01.txt`。

## 早期审核记录

状态：源码修复及离线测试片段已写，未编译、未运行。下表是预期，不是通过记录。

## 静态对照

- `cb2a6215d` 的 `FlameAPI.cpp:239,249,276` 用字符串 `>` 比日期；升级树原先增加了通道过滤，但 `FlameCheckUpdate::getLatestVersionCallback` 没有先定位安装版本。只选 release 时，已安装的较新 beta 从候选集消失，旧 release 只要哈希不同就可能入列；空下载地址甚至先走手动恢复。
- `launcher/api/LauncherApiCatalog.cpp:733–743,813–834` 的 `resource.updates.check` 先在未按发布通道过滤的结果里按 `fileId` 找安装时间，再用 `QDateTime::fromString(..., Qt::ISODate)` 严格比较。当前项缺失或日期非法为 `current-version-not-in-results`；无合格新版为 `up-to-date`。默认通道来自全局设置；显式 `releaseTypes: []` 仅本次允许所有通道。
- Classic 现在先排除其他项目，再按文件 ID 字符串定位安装项，不依赖展示版本号、哈希差异、文件 ID 大小或列表顺序。已安装但查不到有效日期时发 `checkFailed`，无恢复链接，不建下载或依赖。只有 `NOT_INSTALLED`（仅索引）不要求日期下限。API 对缺少实体文件的索引则跳过，二者有意不同。
- `FlameAPI::getLatestVersion` 在分组前剔除不合通道、日期无效以及不严格晚于下限的候选；每个候选按 ISO 时间解析一次。保留实例加载器优先、元数据加载器回退、无加载器及单加载器与未标记文件的比较。无合格新版时只交回当前文件的依赖，不把旧包依赖带入更新。正常下载仍要求非空且变化的哈希（缺文件可恢复）。
- 受限文件不因 `downloadUrl` 为空被提前滤掉。不同 ID 的较新受限文件仍进 `m_blocked`，经项目页生成 `/download/<fileId>`，不构造直接下载；旧、等时、无效日期的受限文件不触发项目查询。API 保留 `requiresManualDownload` 计划项。

## 待整合用例

`tests/FlameChannelIncludes.h.part` 放头文件区，`tests/FlameChannelWorkflow.cpp.part` 是三个 `private slots` 的类内定义。若沿用当前 `tests/classic/*.inc` 结构，在 `ClassicWorkflowTest` 声明对应槽，定义移出类并加 `ClassicWorkflowTest::`。本次未改宿主、主表或其他测试。

`flameChannelLoaderPriority` 直接检查有无加载器、多加载器文件、实例优先级、日期门槛后回退、未标记文件、空通道、无匹配及无效日期。`flameChannelUpdates_data` / `flameChannelUpdates` 以临时实例、真实 Packwiz 索引、本机 HTTP 镜像分别驱动 `FlameCheckUpdate` 和 `LauncherApi::execute("resource.updates.check")`。核对请求次数、下载版本、依赖版本、恢复 URL、API 目标和跳过原因；只生成计划，不执行下载。退出恢复实例目录、镜像、重试、代理与通道设置。

基准为 beta 101，`2026-01-01T23:30:00Z`；release 102，另有更晚的 alpha 103。默认设置混合大小写 `ReLeAsE`。Classic 在测试中按对话框的规则生成参数，不声称覆盖了真实对话框控件。

| 场景 | 预期 |
| --- | --- |
| old-release / restricted-old | 102 为 `2026-01-02T01:00:00+02:00`，实际早 30 分钟；两端均不更新，不查恢复页 |
| equal | `2026-01-02T00:30:00+01:00` 与基准同一时刻，拒绝 |
| missing-current / invalid-current | 不用 102 猜测当前时间；Classic 报检查失败，API 明确跳过 |
| invalid-target / wrong-loader | 无效日期或 Forge 对 Fabric 均不入列 |
| new-release / no-loader | 晚 1 毫秒的 102 可更新，覆盖有、无加载器 |
| restricted-new | Classic 只给手动链接，API 计划标记手动下载 |
| all-once | 本次空通道选择 103；API 随后省略覆盖重新选择 102，设置未变 |
| metadata-only | Classic 可恢复 102；API 缺少文件跳过，不发版本请求 |

## 范围外与未测边界

- `LauncherApiCatalog.cpp` 自行选版，不调用 `FlameAPI::getLatestVersion`。其检查循环按文件 ID 查基准，未像本次 Classic 一样复核回包 `modId`；异常混入其他项目时仍存在差异。本次未改该文件。API 还本地复核游戏版本和加载器交集，Classic 依赖服务端游戏版本筛选并保留加载器优先级，不宣称任意多加载器回包选中同一文件。
- `FlameModIndex.cpp`、`ResourceAPI.cpp` 仍以日期文本预排序；本次两个更新入口不靠该顺序判断新旧，未改浏览页排序、预选或手动选版。未覆盖重复文件 ID、分页、真实外网、批量受限项目、下载应用与依赖安装。此前受限安装回环不能代替本次更新检查。P05 的 Modrinth 镜像分支不在本次范围内。
