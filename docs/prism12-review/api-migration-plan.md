# Launcher API 旧接口迁移执行计划

2026-12-14 · `codex/prism12-review` 工作树 · 已批准。以下源码位置对应本计划首次提交时的升级树。

## 已确认的方案

保留现有公开操作名和响应格式，内部统一采用 `LauncherApi::registerOperation`。让参数声明和处理函数在各业务模块中一起注册。Classic 和 API 需要同一项业务能力时优先调用 Prism 现有模型或提取共享的 C++ 函数。API 负责参数、结果和交互适配。避免引入第二套实例状态、任务执行器或事件总线。

```text
当前    CLI / TUI / NeoUI / MCP → LauncherApi 查表 → OperationService::execute 再按名称判断 → 业务函数
目标    CLI / TUI / NeoUI / MCP → LauncherApi 查表 → 已注册的领域处理函数 → 原生模型或共享业务函数
Classic 保留原生调用路径，复用相同的业务函数和 Qt 通知
```

## 异步执行和验收

- 能异步的耗时操作尽量异步。无模型依赖的扫描和文件处理使用已有后台线程池。依赖 Qt 对象的工作在所属线程取得输入快照，异步执行安全的部分，回到所属线程应用结果。优先复用原生 Task、网络请求及 AsyncTaskRuntime。
- 保留直接调用的最终结果语义，长任务通过现有任务接口提供进度、取消和交互。检查等待期间的状态查询、事件送达、取消、断线清理和嵌套任务恢复。记录仍需同步执行的原因。
- [ ] P0 保存迁移前接口与消费者基准
- [ ] P1–P2 执行下表迁移，核对导入能力和异步路径
- [ ] P3 清理旧分发器、结果依赖、任务重复逻辑和构建引用
- [ ] P4 串行构建与回归，记录验证范围和余项

## 现有依赖

- [旧注册表与补充参数](../../launcher/api/LauncherApi.cpp#L87) 包含 53 个名称。部分参数到表尾才加入，迁移需以最终公开的 schema 为准。保留 `api.batch` 的顺序、取消和失败处理。
- [旧分发器](../../launcher/cli/OperationService.cpp#L534) 对这 53 个名称都有分支。`instance.import` 在 [新版实例模块](../../launcher/api/LauncherApiInstances.cpp#L817) 再次注册，当前 [QHash 写入](../../launcher/api/LauncherApi.cpp#L309) 会覆盖先前的处理函数。剩余 52 项按直接迁移规划，实施前再核实动态注册。
- [任务追踪](../../launcher/api/LauncherApi.cpp#L378) 同时查询 API 与旧服务。旧等待逻辑会恢复外层任务。合并时需验证嵌套任务、取消目标和最终快照。`task.*` 表示当前 API 跟踪的任务，`neo.task.*` 使用进程级异步运行时，不能直接互换。
- `OperationService::success/failure` 在旧实现以外的 17 个文件中有 988 处文本匹配。将其提取为无状态结果函数，保持 `ok`、`exitCode`、`data` 和 `error`，由 LauncherApi 继续补充 `operation` 和 `apiVersion`。此项独立审阅，减少机械改名对行为差异的干扰。

## 三个需要审核的例子

1. [instance.info](../../launcher/cli/OperationService.cpp#L1005) 在原生实例中返回顶层 `minecraftVersion`。[instance.get](../../launcher/api/LauncherApiInstances.cpp#L722) 使用 [InstanceObject 快照](../../launcher/api/LauncherApiObjects.h#L385) 的 `runtime.minecraftVersion`。建议共用模型取值，按公开接口输出不同字段。`instance.list` 保持轻量。后续若统一对外格式，需先清点 NeoUI 缓存、编辑器和外部工具的消费者。
2. [旧导入解析](../../launcher/cli/OperationService.cpp#L1771) 处理 Modrinth 项目和版本链接、CurseForge 文件及受限下载。[当前导入路径](../../launcher/api/LauncherApiInstances.cpp#L265) 将输入交给 InstanceImportTask。下游是否覆盖这些来源需要单独追踪。将缺失且需要保留的能力并入现有来源解析流程，重用新版 Store 选项，再删除旧分支。避免直接恢复已被覆盖的入口。
3. `resource.install` 支持本地文件和直接 URL。`resource.install-version` 选择平台项目版本。两者可以共享落盘和刷新流程，公开输入语义各自保留。

## 分期计划

|阶段|工作范围|完成依据|
|---|---|---|
|0 基线|逐项记录调用方、请求响应、默认值、事件与副作用。保存迁移前二进制的目录快照|对比 `launcher/catalog`、`api.describe`、`tools/list` 及代表性工具调用。用合成数据，凭据不落盘|
|1 小范围验证|先迁移 `startup.status`、`startup.data-location`、`instance-store.list`，每迁一项同步移除旧表和旧分支|三条读路径输出一致。对普通和后台注册增加重名检测，先定位现有重复项|
|2 领域迁移|按下表归属迁移其余 49 项。按读取、写入、交互任务顺序组织改动。独立审阅被覆盖的导入路径|每一项只保留一处注册。逐项核实异常、取消、权限和副作用。完整保留 Classic 行为|
|3 清理旧服务|统一等待和快照追踪，提取结果函数，清理旧类、头文件、构建清单及失效文档|检查所有调用和构建引用。保留翻译上下文或提供迁移映射。旧服务可完全移除|
|4 构建与回归|完成源码审阅后再执行 Pixi/Meson 构建，链接串行。用隔离数据目录比较迁移前后行为|目录及工具定义无未说明差异。覆盖 CLI/TUI、MCP、NeoUI、Classic、任务取消、事件订阅和异常恢复|

本次计划保持连接数和锁策略不变。后续多客户端工作见[协作设计](shared-instance.md)。每批按业务域独立保留差异，若回归失败，回退对应批次，避免长期维护双分发器。

## 逐项核对表

模块名代表建议的业务归属，可复用现有文件。行号链接分别指向旧注册与旧分发。所有项目均为待实施、待验证。

|序号|操作名|源码|建议归属|验收重点|
|---|---|---|---|---|
|1|`instance.list`|[注册](../../launcher/api/LauncherApi.cpp#L95) · [分发](../../launcher/cli/OperationService.cpp#L537)|实例|精简列表及外部实例识别，避免逐行加载完整组件|
|2|`instance.info`|[注册](../../launcher/api/LauncherApi.cpp#L96) · [分发](../../launcher/cli/OperationService.cpp#L568)|实例|与 instance.get 对照平铺和嵌套字段，核对加载器及兼容实例|
|3|`instance.rename`|[注册](../../launcher/api/LauncherApi.cpp#L97) · [分发](../../launcher/cli/OperationService.cpp#L570)|实例|名称校验，保留实例 ID 和变更通知|
|4|`instance.group`|[注册](../../launcher/api/LauncherApi.cpp#L98) · [分发](../../launcher/cli/OperationService.cpp#L572)|实例|空组清除及列表刷新|
|5|`instance.copy`|[注册](../../launcher/api/LauncherApi.cpp#L99) · [分发](../../launcher/cli/OperationService.cpp#L574)|实例|存档、模组、截图等复制开关与失败清理|
|6|`instance.update`|[注册](../../launcher/api/LauncherApi.cpp#L100) · [分发](../../launcher/cli/OperationService.cpp#L576)|实例|组件加载、进度、失败和取消|
|7|`instance.delete`|[注册](../../launcher/api/LauncherApi.cpp#L101) · [分发](../../launcher/cli/OperationService.cpp#L578)|实例|确认、关联实例、回收站与永久删除|
|8|`instance.undo-delete`|[注册](../../launcher/api/LauncherApi.cpp#L102) · [分发](../../launcher/cli/OperationService.cpp#L580)|实例|最近删除项的恢复顺序及失败提示|
|9|`account.list`|[注册](../../launcher/api/LauncherApi.cpp#L103) · [分发](../../launcher/cli/OperationService.cpp#L539)|账号|默认账号、无账号、敏感信息遮蔽|
|10|`account.profile.check-name`|[注册](../../launcher/api/LauncherApi.cpp#L104) · [分发](../../launcher/cli/OperationService.cpp#L541)|账号|名称校验和可用性，不能触发创建|
|11|`account.profile.create`|[注册](../../launcher/api/LauncherApi.cpp#L105) · [分发](../../launcher/cli/OperationService.cpp#L541)|账号|已有档案拒绝，创建后刷新及持久化|
|12|`account.login`|[注册](../../launcher/api/LauncherApi.cpp#L106) · [分发](../../launcher/cli/OperationService.cpp#L816)|账号|微软、离线、第三方登录及交互归属|
|13|`account.configure`|[注册](../../launcher/api/LauncherApi.cpp#L107) · [分发](../../launcher/cli/OperationService.cpp#L562)|账号|第三方端点配置及非敏感字段限制|
|14|`account.set-default`|[注册](../../launcher/api/LauncherApi.cpp#L108) · [分发](../../launcher/cli/OperationService.cpp#L560)|账号|设置与清除默认账号|
|15|`account.refresh`|[注册](../../launcher/api/LauncherApi.cpp#L109) · [分发](../../launcher/cli/OperationService.cpp#L566)|账号|浏览器授权事件及取消后的清理|
|16|`account.remove`|[注册](../../launcher/api/LauncherApi.cpp#L110) · [分发](../../launcher/cli/OperationService.cpp#L564)|账号|确认及移除默认账号后的状态|
|17|`instance.import`|[注册](../../launcher/api/LauncherApi.cpp#L111) · [分发](../../launcher/cli/OperationService.cpp#L818)|实例|已被覆盖，先核实平台项目页、文件直链、本地包和目标 Store|
|18|`instance.launch`|[注册](../../launcher/api/LauncherApi.cpp#L112) · [分发](../../launcher/cli/OperationService.cpp#L820)|实例|账号选择、离线、服务器、等待退出和分离启动|
|19|`resource.list`|[注册](../../launcher/api/LauncherApi.cpp#L113) · [分发](../../launcher/cli/OperationService.cpp#L582)|资源|世界目录、图标开关及资源 ID|
|20|`resource.install`|[注册](../../launcher/api/LauncherApi.cpp#L114) · [分发](../../launcher/cli/OperationService.cpp#L584)|资源|保留本地文件和 URL 直装，区别于按平台版本安装|
|21|`resource.enable`|[注册](../../launcher/api/LauncherApi.cpp#L115) · [分发](../../launcher/cli/OperationService.cpp#L586)|资源|世界范围和启用后模型状态|
|22|`resource.disable`|[注册](../../launcher/api/LauncherApi.cpp#L116) · [分发](../../launcher/cli/OperationService.cpp#L588)|资源|禁用后实际文件名与模型一致|
|23|`resource.remove`|[注册](../../launcher/api/LauncherApi.cpp#L117) · [分发](../../launcher/cli/OperationService.cpp#L590)|资源|确认删除、元数据保留及模型刷新|
|24|`java.list`|[注册](../../launcher/api/LauncherApi.cpp#L118) · [分发](../../launcher/cli/OperationService.cpp#L592)|Java|扫描进度、取消和安装路径|
|25|`settings.list`|[注册](../../launcher/api/LauncherApi.cpp#L119) · [分发](../../launcher/cli/OperationService.cpp#L594)|设置|作用域、过滤、类型、敏感字段遮蔽|
|26|`settings.get`|[注册](../../launcher/api/LauncherApi.cpp#L120) · [分发](../../launcher/cli/OperationService.cpp#L596)|设置|持久化后布尔类型及隐私字段|
|27|`settings.set`|[注册](../../launcher/api/LauncherApi.cpp#L121) · [分发](../../launcher/cli/OperationService.cpp#L598)|设置|设置转换、实例覆盖、下载模块运行时生效|
|28|`settings.reset`|[注册](../../launcher/api/LauncherApi.cpp#L122) · [分发](../../launcher/cli/OperationService.cpp#L600)|设置|恢复默认值与清除实例覆盖|
|29|`settings.export`|[注册](../../launcher/api/LauncherApi.cpp#L123) · [分发](../../launcher/cli/OperationService.cpp#L602)|设置|敏感值默认遮蔽|
|30|`settings.import`|[注册](../../launcher/api/LauncherApi.cpp#L124) · [分发](../../launcher/cli/OperationService.cpp#L604)|设置|导入类型校验及敏感值授权|
|31|`startup.status`|[注册](../../launcher/api/LauncherApi.cpp#L125) · [分发](../../launcher/cli/OperationService.cpp#L606)|启动设置|首次启动、迁移与无界面状态|
|32|`startup.data-location`|[注册](../../launcher/api/LauncherApi.cpp#L126) · [分发](../../launcher/cli/OperationService.cpp#L608)|启动设置|便携和系统目录识别|
|33|`startup.set-data-location`|[注册](../../launcher/api/LauncherApi.cpp#L127) · [分发](../../launcher/cli/OperationService.cpp#L610)|启动设置|复制数据、取消及重启标志|
|34|`instance-store.list`|[注册](../../launcher/api/LauncherApi.cpp#L131) · [分发](../../launcher/cli/OperationService.cpp#L612)|实例存储|多个存储目录及默认项|
|35|`instance-store.add`|[注册](../../launcher/api/LauncherApi.cpp#L132) · [分发](../../launcher/cli/OperationService.cpp#L614)|实例存储|路径校验和便携配置|
|36|`instance-store.update`|[注册](../../launcher/api/LauncherApi.cpp#L133) · [分发](../../launcher/cli/OperationService.cpp#L614)|实例存储|保留 ID、可写状态和路径|
|37|`instance-store.remove`|[注册](../../launcher/api/LauncherApi.cpp#L134) · [分发](../../launcher/cli/OperationService.cpp#L619)|实例存储|只移除登记，不删除磁盘实例|
|38|`instance.store-transfer`|[注册](../../launcher/api/LauncherApi.cpp#L135) · [分发](../../launcher/cli/OperationService.cpp#L624)|实例存储|复制与移动、目标冲突、提交失败清理|
|39|`vanilla-instance.list`|[注册](../../launcher/api/LauncherApi.cpp#L136) · [分发](../../launcher/cli/OperationService.cpp#L651)|实例存储|扫描过滤、隔离路径与来源|
|40|`vanilla-instance.provenance`|[注册](../../launcher/api/LauncherApi.cpp#L137) · [分发](../../launcher/cli/OperationService.cpp#L661)|实例存储|同一实例多个来源标识|
|41|`external-launchers.list-recognizers`|[注册](../../launcher/api/LauncherApi.cpp#L138) · [分发](../../launcher/cli/OperationService.cpp#L681)|识别器|内置及安装的识别器和优先级|
|42|`external-launchers.icon`|[注册](../../launcher/api/LauncherApi.cpp#L139) · [分发](../../launcher/cli/OperationService.cpp#L689)|识别器|图标 ID 校验、大小上限及缺失处理|
|43|`instance.convert.import`|[注册](../../launcher/api/LauncherApi.cpp#L140) · [分发](../../launcher/cli/OperationService.cpp#L704)|格式转换|目标路径选择、复制内容和阻止原因|
|44|`instance.convert.export`|[注册](../../launcher/api/LauncherApi.cpp#L141) · [分发](../../launcher/cli/OperationService.cpp#L725)|格式转换|版本描述、方言、扩展字段及不支持的数据|
|45|`vanilla.loader.install`|[注册](../../launcher/api/LauncherApi.cpp#L142) · [分发](../../launcher/cli/OperationService.cpp#L730)|格式转换|已有元数据与联网解析两条路径及取消|
|46|`sync.profile.save`|[注册](../../launcher/api/LauncherApi.cpp#L143) · [分发](../../launcher/cli/OperationService.cpp#L754)|同步|校验后保存及回读|
|47|`sync.profile.list`|[注册](../../launcher/api/LauncherApi.cpp#L144) · [分发](../../launcher/cli/OperationService.cpp#L759)|同步|配置枚举与序列化|
|48|`sync.profile.remove`|[注册](../../launcher/api/LauncherApi.cpp#L145) · [分发](../../launcher/cli/OperationService.cpp#L770)|同步|无效 ID 及持久化删除|
|49|`sync.profile.plan`|[注册](../../launcher/api/LauncherApi.cpp#L146) · [分发](../../launcher/cli/OperationService.cpp#L779)|同步|预览冲突及多服务端输出，不写入同步内容|
|50|`sync.profile.apply`|[注册](../../launcher/api/LauncherApi.cpp#L147) · [分发](../../launcher/cli/OperationService.cpp#L779)|同步|多服务端部分失败和已执行结果|
|51|`startup.migrate`|[注册](../../launcher/api/LauncherApi.cpp#L148) · [分发](../../launcher/cli/OperationService.cpp#L810)|启动设置|迁移源选择、取消及数据完整性|
|52|`startup.dismiss-migration`|[注册](../../launcher/api/LauncherApi.cpp#L151) · [分发](../../launcher/cli/OperationService.cpp#L812)|启动设置|记住忽略来源|
|53|`startup.complete`|[注册](../../launcher/api/LauncherApi.cpp#L153) · [分发](../../launcher/cli/OperationService.cpp#L814)|启动设置|完成标记及重启后状态|
