# Launcher API 旧接口迁移执行计划

2026-12-14 · `codex/prism12-review` 工作树 · 已批准。回退点为 `95448114f`。历史行号以此提交为准，逐项表链接指向迁移后的代码。

## 已确认的方案

保留现有公开操作名和响应格式，内部统一采用 `LauncherApi::registerOperation`。让参数声明和处理函数在各业务模块中一起注册。Classic 和 API 需要同一项业务能力时优先调用 Prism 现有模型或提取共享的 C++ 函数。API 负责参数、结果和交互适配。避免引入第二套实例状态、任务执行器或事件总线。

```text
基线    CLI / TUI / NeoUI / MCP → LauncherApi 查表 → OperationService::execute 再按名称判断 → 业务函数
实施后  CLI / TUI / NeoUI / MCP → LauncherApi 查表 → 已注册的领域处理函数 → 原生模型或共享业务函数
Classic 保留原生调用路径，复用相同的业务函数和 Qt 通知
```

## 异步执行和验收

- 能异步的耗时操作尽量异步。无模型依赖的扫描和文件处理使用已有后台线程池。依赖 Qt 对象的工作在所属线程取得输入快照，异步执行安全的部分，回到所属线程应用结果。优先复用原生 Task、网络请求及 AsyncTaskRuntime。
- 保留直接调用的最终结果语义，长任务通过现有任务接口提供进度、取消和交互。检查等待期间的状态查询、事件送达、取消、断线清理和嵌套任务恢复。记录仍需同步执行的原因。
- [x] P0 保存迁移前接口与消费者基准
- [x] P1–P2 执行下表迁移，核对导入能力和异步路径
- [x] P3 清理旧分发器、结果依赖、任务重复逻辑和构建引用
- [x] P4 串行构建与回归，记录验证范围和余项

## 执行记录与验证范围

2026-12-14 在 Windows 完成。见 [53 项消费者矩阵](api-consumers.md) 与文末的入口索引。按业务域并行审阅后统一构建。旧表中的 52 个处理函数迁入六个领域文件，`instance.import` 合并到既有的 `LauncherApiInstances.cpp`。注册时检测重名，`ApiResult` 统一生成结果。已删除旧服务的头文件、实现、MOC 与两套构建清单引用，保留原翻译上下文。

- `LauncherApiStores.cpp` 在所属线程取存储、路径和同步配置的值副本。扫描、图标读取、普通跨存储复制、同步文件处理和计划计算通过 QtConcurrent 与原生 Task 执行。复制先写入临时目录，提交前复查源对象、运行状态及目标存储。移动会删除源文件，缺少排他保护时仍同步执行，避免复制期间的更改丢失。
- 需要 Qt 模型的设置读写、实例状态变更及提交留在所属线程。导入、下载、认证、Java 扫描、数据迁移沿用原生任务。直接调用仍返回最终结果。等待期间处理事件，嵌套任务结束恢复外层取消目标，任务被销毁时退出等待。后台文件提交不支持中途取消。
- 旧目录快照由 `tests/api_contract_snapshot.py` 在构建前以 `--record` 保存。Classic 和 NeoUI 的 `launcher/catalog`、`api.describe` 一致，均为 309 项。`tools/list` 为 309 项，规范化后与基线逐字段相同。合并快照 SHA-256 为 `0fd546d219e71977eba450687308ef3e729f007a46cdfa6550f442a0af50ad88`。复现时可用回退点构建的 CLI 重新记录快照，再去掉 `--record` 比对。

|验证项|本次实测|
|---|---|
|Pixi / Meson|Classic 与 NeoUI 安装成功。两者均设置 `backend_max_links=1`，分开构建。Classic 测试 39/39，含 `Task_test` 嵌套、提前销毁及 `ClassicWorkflow_test`|
|迁移回归与存储|基线和新版本分别通过 9 项迁移用例与 5 项外部存储用例。使用临时实例、离线账号和独立运行目录|
|导入|回环 HTTP 镜像测试通过。覆盖本地文件、直链、Modrinth 项目和指定版本、CurseForge 文件、受限下载、错误摘要、取消、不安全元数据和 Store 选项|
|MCP 与 Classic|sidecar 27 项通过，跳过 1 项公网目录。T03 通过初始重放、推送与轮询一致性、运行时查询和取消、退订、断开再连接。保留窗口 512 条，分 74 页读取|
|CLI / TUI|临时实例 `MigrationFixture` 可通过 `--cli instance list --json` 与 `--tui` 菜单 1 读取|
|NeoUI|`u01-neo.mjs` 33/33。安装副本通过 `test-webui`，覆盖 API、事件、管理器、切换和持久化、错误恢复及 Deck 启动失败重试|

### 复测命令

```powershell
$env:LUNA_USE_PCH='true'
$env:LUNA_BUILD_TESTING='true'
pixi run install release
$env:QT_QPA_PLATFORM='offscreen'
pixi run meson test -C build-meson-release --suite LunaLauncher --no-rebuild -j 1
Remove-Item Env:QT_QPA_PLATFORM
Remove-Item Env:LUNA_BUILD_TESTING
$env:CARGO_BUILD_JOBS='1'
pixi run install-webui release
pixi run test-webui release
node --test docs/prism12-review/u01-neo.mjs
python -B tests/api_contract_snapshot.py install-release/lunalauncher-cli.exe build-meson-release/api-95448114f.json
python -B tests/api_contract_snapshot.py install-webui-release/lunalauncher-cli.exe build-meson-release/api-95448114f.json
# $exe 指向隔离安装副本中的 lunalauncher-cli.exe，存储测试会切换便携目录。
foreach ($suite in 'api_migration_smoke','api_import_sources','external_instance_store_smoke','api_sidecar_smoke') {
    python -B "tests/$suite.py" --exe $exe
}
python -B -c "import sys,pathlib;sys.path.insert(0,'docs/prism12-review');import t03;t03.HERE=pathlib.Path('build-meson-release');sys.exit(t03.main('new'))"
```

以上结果覆盖目录契约与代表性业务路径。未逐一实测 53 项的所有分支，未用真实微软账号登录，未运行公网目录测试或实际进入游戏。未重新打包或发布。旧版安装包验证记录仍对应迁移前的构建。

## 迁移前依赖（95448114f）

- 旧注册表与补充参数（`api/LauncherApi.cpp:87`） 包含 53 个名称。部分参数到表尾才加入，迁移需以最终公开的 schema 为准。保留 `api.batch` 的顺序、取消和失败处理。
- 旧分发器（`cli/OperationService.cpp:534`） 对这 53 个名称都有分支。`instance.import` 在 新版实例模块（`api/LauncherApiInstances.cpp:817`） 再次注册，当前 QHash 写入（`api/LauncherApi.cpp:309`） 会覆盖先前的处理函数。剩余 52 项按直接迁移规划，实施前再核实动态注册。
- 任务追踪（`api/LauncherApi.cpp:378`） 同时查询 API 与旧服务。旧等待逻辑会恢复外层任务。合并时需验证嵌套任务、取消目标和最终快照。`task.*` 表示当前 API 跟踪的任务，`neo.task.*` 使用进程级异步运行时，不能直接互换。
- `OperationService::success/failure` 在旧实现以外的 17 个文件中有 988 处文本匹配。将其提取为无状态结果函数，保持 `ok`、`exitCode`、`data` 和 `error`，由 LauncherApi 继续补充 `operation` 和 `apiVersion`。此项独立审阅，减少机械改名对行为差异的干扰。

## 迁移前的三个审核重点

1. instance.info（`cli/OperationService.cpp:1005`） 在原生实例中返回顶层 `minecraftVersion`。instance.get（`api/LauncherApiInstances.cpp:722`） 使用 InstanceObject 快照（`api/LauncherApiObjects.h:385`） 的 `runtime.minecraftVersion`。建议共用模型取值，按公开接口输出不同字段。`instance.list` 保持轻量。后续若统一对外格式，需先清点 NeoUI 缓存、编辑器和外部工具的消费者。
2. 旧导入解析（`cli/OperationService.cpp:1771`） 处理 Modrinth 项目和版本链接、CurseForge 文件及受限下载。当前导入路径（`api/LauncherApiInstances.cpp:265`） 将输入交给 InstanceImportTask。下游是否覆盖这些来源需要单独追踪。将缺失且需要保留的能力并入现有来源解析流程，重用新版 Store 选项，再删除旧分支。避免直接恢复已被覆盖的入口。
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

53 项均已核对单一注册点。链接指向当前实现，右侧两列行号分别对应 `95448114f` 的 `launcher/api/LauncherApi.cpp` 与 `launcher/cli/OperationService.cpp`。验收重点列保留原审阅要求，实际运行覆盖以验证记录为准。

|序号|操作名|源码|业务归属|验收重点|
|---|---|---|---|---|
|1|`instance.list`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L329) · `95/537`|实例|精简列表及外部实例识别，避免逐行加载完整组件|
|2|`instance.info`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L331) · `96/568`|实例|与 instance.get 对照平铺和嵌套字段，核对加载器及兼容实例|
|3|`instance.rename`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L333) · `97/570`|实例|名称校验，保留实例 ID 和变更通知|
|4|`instance.group`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L336) · `98/572`|实例|空组清除及列表刷新|
|5|`instance.copy`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L345) · `99/574`|实例|存档、模组、截图等复制开关与失败清理|
|6|`instance.update`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L347) · `100/576`|实例|组件加载、进度、失败和取消|
|7|`instance.delete`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L353) · `101/578`|实例|确认、关联实例、回收站与永久删除|
|8|`instance.undo-delete`|[InstanceManagement](../../launcher/api/LauncherApiInstanceManagement.cpp#L359) · `102/580`|实例|最近删除项的恢复顺序及失败提示|
|9|`account.list`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L574) · `103/539`|账号|默认账号、无账号、敏感信息遮蔽|
|10|`account.profile.check-name`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L580) · `104/541`|账号|名称校验和可用性，不能触发创建|
|11|`account.profile.create`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L588) · `105/541`|账号|已有档案拒绝，创建后刷新及持久化|
|12|`account.login`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L596) · `106/816`|账号|微软、离线、第三方登录及交互归属|
|13|`account.configure`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L621) · `107/562`|账号|第三方端点配置及非敏感字段限制|
|14|`account.set-default`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L639) · `108/560`|账号|设置与清除默认账号|
|15|`account.refresh`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L646) · `109/566`|账号|浏览器授权事件及取消后的清理|
|16|`account.remove`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L653) · `110/564`|账号|确认及移除默认账号后的状态|
|17|`instance.import`|[Instances](../../launcher/api/LauncherApiInstances.cpp#L949) · `111/818`|实例|已被覆盖，先核实平台项目页、文件直链、本地包和目标 Store|
|18|`instance.launch`|[Accounts](../../launcher/api/LauncherApiAccounts.cpp#L661) · `112/820`|实例|账号选择、离线、服务器、等待退出和分离启动|
|19|`resource.list`|[InstalledResources](../../launcher/api/LauncherApiInstalledResources.cpp#L265) · `113/582`|资源|世界目录、图标开关及资源 ID|
|20|`resource.install`|[InstalledResources](../../launcher/api/LauncherApiInstalledResources.cpp#L271) · `114/584`|资源|保留本地文件和 URL 直装，区别于按平台版本安装|
|21|`resource.enable`|[InstalledResources](../../launcher/api/LauncherApiInstalledResources.cpp#L280) · `115/586`|资源|世界范围和启用后模型状态|
|22|`resource.disable`|[InstalledResources](../../launcher/api/LauncherApiInstalledResources.cpp#L282) · `116/588`|资源|禁用后实际文件名与模型一致|
|23|`resource.remove`|[InstalledResources](../../launcher/api/LauncherApiInstalledResources.cpp#L287) · `117/590`|资源|确认删除、元数据保留及模型刷新|
|24|`java.list`|[InstalledResources](../../launcher/api/LauncherApiInstalledResources.cpp#L290) · `118/592`|Java|扫描进度、取消和安装路径|
|25|`settings.list`|[Settings](../../launcher/api/LauncherApiSettings.cpp#L456) · `119/594`|设置|作用域、过滤、类型、敏感字段遮蔽|
|26|`settings.get`|[Settings](../../launcher/api/LauncherApiSettings.cpp#L460) · `120/596`|设置|持久化后布尔类型及隐私字段|
|27|`settings.set`|[Settings](../../launcher/api/LauncherApiSettings.cpp#L464) · `121/598`|设置|设置转换、实例覆盖、下载模块运行时生效|
|28|`settings.reset`|[Settings](../../launcher/api/LauncherApiSettings.cpp#L469) · `122/600`|设置|恢复默认值与清除实例覆盖|
|29|`settings.export`|[Settings](../../launcher/api/LauncherApiSettings.cpp#L473) · `123/602`|设置|敏感值默认遮蔽|
|30|`settings.import`|[Settings](../../launcher/api/LauncherApiSettings.cpp#L476) · `124/604`|设置|导入类型校验及敏感值授权|
|31|`startup.status`|[Startup](../../launcher/api/LauncherApiStartup.cpp#L74) · `125/606`|启动设置|首次启动、迁移与无界面状态|
|32|`startup.data-location`|[Startup](../../launcher/api/LauncherApiStartup.cpp#L76) · `126/608`|启动设置|便携和系统目录识别|
|33|`startup.set-data-location`|[Startup](../../launcher/api/LauncherApiStartup.cpp#L78) · `127/610`|启动设置|复制数据、取消及重启标志|
|34|`instance-store.list`|[Stores](../../launcher/api/LauncherApiStores.cpp#L529) · `131/612`|实例存储|多个存储目录及默认项|
|35|`instance-store.add`|[Stores](../../launcher/api/LauncherApiStores.cpp#L531) · `132/614`|实例存储|路径校验和便携配置|
|36|`instance-store.update`|[Stores](../../launcher/api/LauncherApiStores.cpp#L543) · `133/614`|实例存储|保留 ID、可写状态和路径|
|37|`instance-store.remove`|[Stores](../../launcher/api/LauncherApiStores.cpp#L555) · `134/619`|实例存储|只移除登记，不删除磁盘实例|
|38|`instance.store-transfer`|[Stores](../../launcher/api/LauncherApiStores.cpp#L558) · `135/624`|实例存储|复制与移动、目标冲突、提交失败清理|
|39|`vanilla-instance.list`|[Stores](../../launcher/api/LauncherApiStores.cpp#L564) · `136/651`|实例存储|扫描过滤、隔离路径与来源|
|40|`vanilla-instance.provenance`|[Stores](../../launcher/api/LauncherApiStores.cpp#L572) · `137/661`|实例存储|同一实例多个来源标识|
|41|`external-launchers.list-recognizers`|[Stores](../../launcher/api/LauncherApiStores.cpp#L575) · `138/681`|识别器|内置及安装的识别器和优先级|
|42|`external-launchers.icon`|[Stores](../../launcher/api/LauncherApiStores.cpp#L578) · `139/689`|识别器|图标 ID 校验、大小上限及缺失处理|
|43|`instance.convert.import`|[Stores](../../launcher/api/LauncherApiStores.cpp#L581) · `140/704`|格式转换|目标路径选择、复制内容和阻止原因|
|44|`instance.convert.export`|[Stores](../../launcher/api/LauncherApiStores.cpp#L591) · `141/725`|格式转换|版本描述、方言、扩展字段及不支持的数据|
|45|`vanilla.loader.install`|[Stores](../../launcher/api/LauncherApiStores.cpp#L604) · `142/730`|格式转换|已有元数据与联网解析两条路径及取消|
|46|`sync.profile.save`|[Stores](../../launcher/api/LauncherApiStores.cpp#L614) · `143/754`|同步|校验后保存及回读|
|47|`sync.profile.list`|[Stores](../../launcher/api/LauncherApiStores.cpp#L620) · `144/759`|同步|配置枚举与序列化|
|48|`sync.profile.remove`|[Stores](../../launcher/api/LauncherApiStores.cpp#L625) · `145/770`|同步|无效 ID 及持久化删除|
|49|`sync.profile.plan`|[Stores](../../launcher/api/LauncherApiStores.cpp#L631) · `146/779`|同步|预览冲突及多服务端输出，不写入同步内容|
|50|`sync.profile.apply`|[Stores](../../launcher/api/LauncherApiStores.cpp#L641) · `147/779`|同步|多服务端部分失败和已执行结果|
|51|`startup.migrate`|[Startup](../../launcher/api/LauncherApiStartup.cpp#L83) · `148/810`|启动设置|迁移源选择、取消及数据完整性|
|52|`startup.dismiss-migration`|[Startup](../../launcher/api/LauncherApiStartup.cpp#L87) · `151/812`|启动设置|记住忽略来源|
|53|`startup.complete`|[Startup](../../launcher/api/LauncherApiStartup.cpp#L90) · `153/814`|启动设置|完成标记及重启后状态|
