# Luna → Prism 12 手工迁移

> 下载模块现名为 [Luna.Download](../LUNA-DOWNLOAD-INTEGRATION.md)。本目录保留迁移时的文件名、接口名和实测输出，便于与当时的提交核对。

[外部 Prism 12 实例挂载与验收清单](external-prism.md)

[Prism 12 遗漏项补齐与二次复核](recheck.md)

[多客户端协作与上游模块替换原则](shared-instance.md)

[Launcher API 迁移执行计划](api-migration-plan.md)

## 2026-12-14 资源下载与 Rust 更新器复测

本轮使用 `build-meson-release/compact12-verified/` 中的修复包，见 [验证记录](compact12-verified.json)。下方旧包与 Sandbox 记录保留作对照，旧包哈希不适用于当前 Neo 二进制。中间构建 `compact12-feedback` 有前端暂存文件滞后，不作为交付包。

- [x] PCL 详情和勾选即查版本，保留有效选择，处理过期请求。HTML 简介按白名单重建，来源去重。`node --test neo-ui/tests/resource-*.test.mjs docs/prism12-review/u01-neo.mjs` 46 项通过。Edge 挂载真实 Vue 下载窗口、详情和选择控件，使用模拟 API 及对话框外壳验证交互，未访问线上 CurseForge。
- [x] Rust 29 项通过。真实 SFX 在临时目录复现子文件占用导致错误 5，旧安装保留，释放后以 UserData 为工作目录启动更新成功。已验证短期目录锁重试、外部 Setup 锁定回滚、损坏包拒绝及验证失败回滚。未确定截图机器上的持锁进程。
- [x] Pixi 安装、严格类型检查、前端暂存文件哈希核对通过。Compact 11.0.2 升级、同版修复和修复后 Neo smoke 通过。`tests/windows_update_handoff_smoke.py --installation install-webui-release --setup <本地修复包>` 验证真实 Neo 和 CLI 退出后直接运行本地 Rust SFX，保留同一临时安装的便携数据。在线下载交接使用替身，未对修复包重跑 Sandbox 或 UAC。

## 2026-12-14 Windows 本地验收

本次审阅基于 `cb2a6215d`，手工移植 `9e44e925e` 和维护增量 `9119acc19`。工作树分支 `codex/prism12-review`，未提交或发布。`cases.csv` 记录 48 项验收的实际覆盖面。`files.csv` 记录 847 个上游路径的处理决定，`local.csv` 覆盖 2797 个 Luna 路径，其中 251 项转到主表。各阶段原始结论保留，最终范围见 [Windows 本地验证](windows-final.md)。

从升级树根目录运行 `python -B -X utf8 docs/prism12-review/check.py --release` 检查审阅完整性、用例状态和旧网络工厂。运行 `python -B docs/prism12-review/verify-artifact.py` 另外核对本地二进制、前端暂存文件、截图哈希与安装包证据。后者依赖本机保留的构建目录和安装副本。

## 2026-12-13 验证进度

逐文件源码审阅结束，已进入构建及回归阶段。以 `cases.csv` 追踪当前验收范围。下文早期“未验证”记录保留当时的判断。

- Windows Classic 旧版 36/36、新版 39/39。Pixi 使用 `backend_max_links=1`，测试链接按工作树错开，复跑原生套件使用 `--no-rebuild`。
- `runtime-matrix.py` 在临时副本运行 16 组，`runtime-old.json` 保留旧版 FTB 目录、JarMod 无有效选项超时和两个过时主题断言的失败。主题修正后两版另见 `theme-runtime.json`。`runtime-new.json` 记录升级版回归结果。公网及外部整合包不在默认范围。
- 订阅回放与前端生命周期见 `t03.md`、`t06.md`、`t07.md`、`t09.md`，下载后端见 `n08.md`、`aria2.md`。各报告的哈希对应各次运行，不能视作最终打包版本的签收。

## 早期源码记录


N01/N02/N04 源码进度（未验证）：Request 以单次定时器处理 429 和换源，保持 Task 运行态直至统一收尾。尾段与 readyRead 共用写入路径，取消优先于换源，清理前保存具体错误。主程序及更新器的 MOC 输入指向 Request.h。ApiRequest POST 传递选项，文件只安装一个元数据代理。仍需迁移 Result、原生校验、资源调用方与旧工厂，并验证取消及各后端回退。

执行顺序：先完成逐文件源码审阅、手工移植与调用方重构，再集中执行 Pixi + Meson 构建、运行、回归、打包与升级验证。源码阶段不启动构建或测试，未验证项不勾选。

下载取消（源码迁移中，未验证）：LoaderDownload 在 WhenAll 和文件槽释放后通知终态；Exports 等待者不再与句柄释放竞争；PclDownloadTask、PclDownloadBatchTask 收到原生终态后再释放或回退。

父任务取消（源码迁移中，未验证）：ConcurrentTask.cpp/.h 区分待启动和已执行任务，取消时停止派发，等待活动子任务通知后再结束。NetJob.cpp/.h 复用父类取消流程，停止期间禁止自动重试。SequentialTask.cpp 和 MultipleOptionsTask.cpp 在停止时不提前判定失败或成功。保留 Task::start 进入子任务执行入口的语义，避免已设置 AbortedByUser 的下载遗漏结束信号。待核对 Qt 无 reply、Aria2 无 gid、跨线程派发、重入与重复启动；集中验证取消、超时、失败与最后一个文件完成竞态。

Aria2 与 PCL.Download 对齐（源码迁移中，未验证）：Aria2Download 使用 `.PCLDownloading` 作为不完整文件标记，完成后才搬到目标路径。用户取消和停滞回退只请求 aria2 终止，收到 `removed` 终态后才删除临时文件或启动 Qt 回退。Aria2Manager 在进程已退出时补发移除终态，避免任务永久等待。待集中验证 RPC 失败、进程退出、GID 重映射、取消与重试重入。

Aria2 竞态修复（源码合入未验证）：完成事件先检查取消意图，避免取消后搬运文件并报告成功。停滞原因在 `removed` 确认期间保留。Aria2Manager 为状态查询增加序号，忽略旧的 `tellStatus` 响应和退休 GID，`forceRemove` RPC 失败不再伪造移除终态。临时文件打开失败会清理，完成搬运增加有限重试。待集中验证 RPC 丢包、完成与取消并发、状态轮询与 WebSocket 乱序、进程重启和待添加任务响应丢失。

Request 内部命名迁移（源码合入未验证）：将 Luna 原 `NetRequest.cpp` 的唯一实现提升为 `Request.cpp`，`NetRequest.h` 仅保留兼容别名，构建源列表不再编译旧实现文件。PCL、aria2、上传、截图和旧 API 调用方暂时通过别名共享同一个 Request 实现，避免并行维护两套请求状态机。后续继续把 Prism 12 的 HTTP 方法、Result 错误传播和 Sink/Validator 新接口手动接入，并逐项迁移旧工厂。

Request 行为修复（源码合入未验证）：恢复 `AutoRetry` 选项和 `Retry-After` 延迟，增加重定向上限，重试前清理 Sink，取消时停止延迟任务并在无活动 reply 时发出终态，缺少网络管理器或 reply 时返回失败，并优先保留 Sink 的具体错误。待验证普通 API 429、重定向循环、取消与重试竞态、直接启动请求和错误传播。

API Header 兼容（源码合入未验证）：恢复 `ModrinthDownloadMeta`、`modrinth-download-meta`、Modrinth 下载 host 和 Forge CDN host，ApiRequest 文件工厂增加带元数据的兼容重载。待核对生成的 BuildConfig、Modrinth 下载地址校验和 API Header 与 Luna 本地 host 配置的组合。

固定 Luna cb2a6215d、Prism 11.0.2 9a9e8573a、12.0.0 9e44e925e、维护增量 9119acc19。用共同祖先 194b72f18 补查，删除、增加分列。禁止自动合并，保留对外行为而非逐行保留旧实现。

## API 与 NeoUI 重构范围

上游重构若能消除重复状态、明确对象寿命或简化失败与取消传播，并且可以承载 Luna 的行为，则 Luna 对应模块必须同步重构，包括 API、NeoUI 共享客户端和各主题调用方。保留旧实现须在逐文件意见中说明缺失能力及取舍。外部兼容入口只做参数和结果转换；若数据结构不兼容，新增版本或能力协商。不得长期并行运行两套内部模型。

| 上游变化 | Luna 同步迁移范围 | 验收要求 |
|---|---|---|
| Request、ApiRequest 和 Sink 统一 | 下载策略选择 Qt、PCL 或 Aria2，API、CLI、Classic 和后台任务直接使用新版请求，删除旧工厂 | N01–N05：同一请求只选择一次后端，换源、校验、提交与终态可追踪 |
| 安装任务改为异步阶段 | 整合包安装器、AsyncTaskRuntime、交互等待与任务中心共同使用阶段结果 | T04、P01、P02：取消清理完才释放实例锁，不靠嵌套事件循环维持任务寿命 |
| 多根实例与启动控制器归属调整 | InstanceStoreRegistry 负责来源，实例持有控制器，订阅端观察同一启动任务 | L01、L02：跨库覆盖不写错目录，主动停止不误报崩溃 |
| 资源模型区分页面与列 | API 投影稳定字段，Classic 和 Neo 使用同一资源身份；各页面单独存显示偏好 | P04、U03：重排不改变绑定，三个模组页互不覆盖 |
| Result 明确失败路径 | 文件、归档、网络及任务边界统一转换错误，API 保留错误结构 | F01、F02、T01：失败不提交半成品，只有一个终态 |

上述是迁移要求，不代表已经实施。每组关闭前需核对旧实现的剩余引用、消费者切换和新旧客户端回归证据。

- 任务：PCL useTaskEvents.ts 的 waitForTask 使用 task 事件加 neo.task.status，而 subscribeTaskSnapshots 先调用 neo.task.subscribe 再安装 onStream，未自行恢复丢失批次。核对传输层是否缓存首批；用 T07 强制制造注册间隙和退订竞态。将回放、按订阅序号去重、缺口恢复和释放集中在共享客户端，主题只负责展示。不假定不同订阅的序号可比较。
- 资源：Prism 12 ResourceFolderModel 增加 VersionColumn 和 FileNameColumn，ModFolderModel 把图片能力和图标从列拆出。维护分支又区分 mods、coremods、nilmods。API 以稳定资源标识和具名字段传递版本、文件名和状态，不向 Neo 暴露 Qt 列号或绘制代理。排序和列宽属页面偏好，不应改变资源身份。用 P04 验证迁移前后关联和旧客户端读取。

## 阶段

- [x] 固定差异、事件检索证据和本地差异索引。
- [ ] 0 逐文件核对上下游、完整相关函数、调用方及事件顺序。没有文本冲突也要审。
- [ ] 1 隔离副本录制旧版基准。记录命令、输入、版本和事件顺序；归一化时间与 ID，保留关联关系。
- [ ] 2 Meson C++23、Qt、Result、平台依赖和 CI。
- [ ] 3 Task、观察适配器、快照、交互和取消。
- [ ] 4 Request、NetJob、Sink、下载后端、镜像和缓存。同阶段迁完调用方并删除 Download、Upload、ApiDownload、ApiUpload、NetRequest 的旧类型、别名、转发头和构建引用。运行 `python docs/prism12-review/check.py --network`，再全量构建并人工核对未限定命名空间的引用。对外协议兼容不要求保留内部工厂。
- [ ] 5 文件、JSON、归档、迁移及失败清理。
- [ ] 6 实例库、账户、Java、启动、命令与日志。
- [ ] 7 整合包、依赖、导入导出、资源与更新。
- [ ] 8 Classic、Neo 各主题及本地化；单独核对维护增量。
- [ ] 9 安装、升级、回退、旧数据回读及发布包验证。

在仓库根运行 `python docs/prism12-review/check.py`。按模块逐文件对照旧行为、上游和 Luna 调用方后分批实施，跨模块依赖单独记录，不把源码判断当作运行基准。每阶段独立回归。全量 `--ready` 仍须通过逐文件审核及基准检查，`--release` 另查实施与验证。

files.csv 是上游主表；状态为待审、关键点初审、已审。意见写明行为、消费者及取舍，维护增量另写维护意见。决策为移植、融合、重写、保留、不适用。用例填 cases.csv 编号，空格分隔。实施记录填提交或保留理由，验证证据填测试结果路径。local.csv 收录 Luna 全差异，交集见主表，其他路径分别记录影响及用例或不适用理由。audit.py 只再生 evidence.csv，词法命中不能代替审核。新发现的行为继续追加用例。

## 首批风险

### 任务终态对照（T01、T04）

cb2a6215d 的 Task.cpp:137 在非运行态直接返回，不发 aborted 或 finished。12.0.0 的 Task.h 把检查提前到默认 abort，避免无效调用的诊断，但不新增排队完成事件。此结论不涵盖重写 abort 的子类。AsyncTaskRuntime::cancel 对排队记录自行写终态并移出 pending，对运行中的导入则等待清理，不能将两者统一成等待 Task::finished。

运行态三条路径先 setTransferRate(0)，再写状态，发 failed、aborted 或 succeeded，最后发 finished。速率未变时不会发 transferRate，不能依赖零速率触发完成。测试需从非零速率和初始零速率各跑一次；检查同步回调是否重入，并检查同一 Task 重启后旧失败原因是否残留。此处是源码结论，尚非运行基准。

- Task.h 新增运行态判断，不能假定 abort 返回真就会发 finished。AsyncTaskRuntime.cpp:655 的排队取消与导入清理必须区分，后者清理完成才释放锁。Task.cpp:122 三种终态清零速率，代理按 UID 保存步骤。
- LaunchTask.cpp:200 先标记用户意图再取消，回调可能同步结束。LauncherApiStreams.cpp:139 读取任务日志、退出信息并过滤历史任务，迁移控制器不能提前销毁任务。
- MinecraftInstance.cpp:1349 使用追加 Shell 选项，新 LaunchCommand 只接收阶段名和命令。包装器也要适配参数返回类型。
- PclDownloadTask.cpp:285 需要外部数据校验，304 行读取缓存 MD5。Task_test.cpp:112 覆盖非请求任务失败，禁止无条件转成 Request。
- InstanceList.cpp:661 直接连接带参数的 propertiesChanged。上游改为无参，需绑定具体实例。LauncherApiStreams.cpp:190 依赖 instancesChanged 重扫，验证刷新与订阅顺序。

### aria2 与 PCL.Download 生命周期对照（源码修改，未验证）

- [x] 对照 LoaderDownload.cs 的 WhenAll 和取消路径。Aria2Download.cpp/.h 等待添加回调、传递 GID 变更后的停止请求、按尝试隔离临时文件，先校验预期大小和摘要再同目录替换，文件占用时异步重试。
- [x] Aria2Manager.cpp 不再用 forceRemove 回执或单次 tellStatus 失败推断写入结束。
- [x] Aria2Manager.cpp/.h 合并同一 GID 的轮询和 WebSocket 查询，设置本地 RPC 传输超时，进程退出时废弃旧查询和旧添加回调。仅源码审阅，未验证。
- [ ] 回归：状态回包延迟超过轮询周期、重启后旧回包迟到、状态回包 GID 不匹配。
- [x] 源码：Validator.h、ChecksumValidator.h 对齐 Prism 12 Result 接口；meta/BaseEntity.cpp 保留 Luna 元数据解析。Sink.h 外部校验供 Aria2Download.cpp 和 PclDownloadTask.cpp 共用，移除 PclValidationReply，aria2 提交前执行自定义校验并复用缓存 MD5。未构建验证。
- [x] PclDownloadTask.cpp/.h 单文件及批量代理：有注册校验器时改用同目录独立暂存文件，校验成功才替换目标并刷新缓存。仅源码修改。
- [x] Sink.h 校验辅助方法去除 bool 包装，FileSink.cpp、ByteArraySink.h、PasteUpload.cpp 保留实际校验错误；文件短写报告实际字节数。仅源码修改。
- [x] 源码迁移（未构建）：Sink.h、Request.cpp、ByteArraySink.h、DummySink.h，以及 FileSink、MetaCacheSink、PasteUpload、ImgurUpload、ImgurAlbumCreation 的头文件和实现共 14 个文件。初始化区分 Ok/CacheHit/错误，写入及结束返回 Result，取消不再返回任务状态。保留外部校验和 Luna 换源路径。
- [ ] 验证缓存命中、304 与空文件、短写、校验失败换源、三种日志服务、截图和相册创建响应及取消事件次数。
- [x] HttpMetaCache.h/.cpp、MetaCacheSink.cpp、Aria2Download.cpp、PclDownloadTask.cpp：持久化秒级 last_refresh，旧索引回退到毫秒文件时间换算；三个后端在成功刷新缓存时更新时间。Expires 按 HTTP 日期解析。源码修改，未验证。
- [ ] 验证旧索引首次加载、304 后重启、Age 与 Expires 边界、永久条目及原生后端切换时的条件请求头。
- [x] 源码：过期条目标记 stale 并保留条件请求信息；304 缺少响应头时沿用摘要、ETag、Last-Modified 和有效期，缺少文件时报错；原生下载替换内容后清理旧 HTTP 标识。未运行验证。
- [x] Request.h/.cpp 和 ApiRequest.h：引入 HttpMethod、Spec、PostData 和三种请求体工厂。ApiRequest 的内存 GET/POST 使用新入口，保留 ForceQt=4、AutoRetry=8。仅源码修改，未构建。
- [ ] 审阅并迁移旧 Upload、ApiUpload、ApiDownload 和 Download 调用方，统一 API 头、LocalYggdrasil 路由和原生后端选择；验证重试重新创建请求体、上传生命周期和错误传播。
- [x] 源码：Flame、Modrinth 的 JSON POST 转到 ApiRequest；普通 JSON POST 转到 Request，保留调用方请求头及响应处理。尚未构建验证。
- [x] 移除 launcher/net/Upload 和 ApiUpload 的头文件与实现，以及 launcher/CMakeLists.txt、launcher/source_lists/meson.build 中的源码及 MOC 条目。仅核对源码引用，待构建。
- [x] 源码：ApiRequest 缓存及文件工厂直接选择 Luna Download 后端，保留 Download::Ptr 与 ForceQt。迁移 BaseEntity、ATLauncher、Flame、Technic、LauncherApiServer、MainWindow 和资源列表的文件及缓存调用。未构建验证。
- [x] 源码：Download::getReply 的 progressSource、LocalYggdrasil 条件请求处理移入 Request 无请求体 GET 分支。迁移 LauncherApiCatalog、LauncherApiPacks、LauncherApiSpecial、OperationService、InstanceImportTask、AssetsUtils、Library、AssetUpdateTask、ATLPackInstallTask、SolderPackInstallTask、HangarAPI、FlameAPI、FlameCheckUpdate、VariableSizedImageObject、AtlListModel、AtlOptionalModDialog、TechnicPage 和 TechnicModel。未构建验证。
- [x] 源码：CleanroomMeta、ResourceAPI、SingleZipPackInstallTask、ModrinthAPI、legacy_ftb PackFetchTask/PackInstallTask、LegacyFMLLibrariesTask、ManagedPackPage、ModrinthPage、ResourceDownloadTask、ModrinthInstanceCreationTask 迁移引用；删除 ApiDownload.h/.cpp 和 CMake/Meson 登记。未构建。
- [x] 源码：Modrinth 整合包使用单任务有序换源，移除失败回调伪成功。ResourceFolderModel、ResourceDownloadTask、ModrinthCheckUpdate、GetModDependenciesTask、ResourceInstallTask、ResourceUpdateDialog、ResourceDownloadDialog、ResourcePage、ResourceModel 传递下载原因、版本与父版本；ModPage、PluginPage、ShaderPackPage 去除重复覆盖。未验证。
- [x] 源码：随包 PCL.Download 强制使用 pcl_download_start_v2，移除旧单文件/批量启动导出、解析和 Qt 兼容分支。PclDownloadLibrary、PclDownloadTask、PclDownloadBatchTask、NetJob 共享逐文件 sources 描述；Exports.cs、DownloadFile.cs、FileDownloader.cs 按来源绑定请求头并限制跨站传递。保留用户设置的故障回退。
- [x] 更新 test_smoke.py、test_progress.py、test_concurrency.py、test_transfer_limits.py 的 ABI 调用；并发服务检查逐文件请求头。仅改源码，均未运行。
- [ ] 最终 Pixi/Meson 重建并检查安装包 DLL 导出、升级替换、单文件、批量、分片、跨站重定向、换源、取消与故障回退；验证普通安装、递归依赖、更新、整合包多源失败和成功事件、进度来源、缓存及校验。
- [x] 源码：Request.h/.cpp 接管文件、缓存、内存 GET、摘要和大小校验；移除 Download.h/.cpp 及 launcher/CMakeLists.txt、launcher/meson.build、launcher/source_lists/meson.build 中的主程序和 updater 条目。PCL 和 aria2 直接继承 Request；内部 NetRequest 类型、MirrorDownload 前置声明和 Library/DownloadIntegrity 测试源码同步迁移，NetRequest.h 仅留对外别名。
- [x] 源码：外层重新启动请求恢复原始地址和换源索引，内部定时重试不重置；PCL 取消等待原生终态，批量用户取消与停滞失败分开，aria2 Qt 回退转发诊断。未运行验证。
- [ ] 回归：失败重启、跨来源重试、单项/批量中途取消与异常终态，核对 Classic、API、NeoUI 的步骤详情和事件次数。核对 updater 无应用宏构建。
- [x] Sink.h、Request.cpp、Aria2Download.cpp：流式校验按每次初始化重置接收字节数，仅声明大小也执行校验；aria2 不再额外读一遍文件计算同一摘要。DownloadIntegrity_test.cpp 增补短文件后换源的用例，尚未执行。
- [ ] 集中回归：POST 请求头仅添加一次、失败响应仍可读取、重试与取消信号、CLI 和 Classic 创建档案、两种模组平台的批量查询。
- [ ] PCL 旧文件复用与断点恢复、批量取消和校验失败保留旧目标、解析失败换源及缓存一致性验证。
- [ ] addUri 回执丢失对账、持续 RPC 失败时有界恢复、跨启动续传与孤立文件回收。
- [ ] 集中验证取消与完成竞态、缓存、换源、Qt 回退、校验失败保留原文件、进程重启和并发同目标。

### 原生任务接口与上传迁移
- [x] N08 源码。单项和批量共用 start_v2、状态、详情、取消和释放。Windows 只加载程序目录下的 PCL.Download.dll。旧库缺少必需导出时初始化失败，不调用旧 ABI。
- [x] N06 源码。SkinRequests 替代三组请求子类。用户名查询串联资料解析与下载，临时文件通过 SkinList 安装。修正已有披风图片的列表预览。
- [x] N07 源码。ImgurAPI 替代两组上传子类。Classic 和 Luna API 共用请求构造，保留 API 的部分成功结果。
- [ ] 集中验证 N06、N07、N08。核对旧 DLL 和缺库时的故障回退，安装升级必须同步替换启动器和原生库。
- [x] N08 源码。NetJob 只将已加载原生库的 HTTP(S) 任务委托给批量下载。加载失败交回单项任务，按 PclDownloadFallbackToQt 决定报错或回退。四个 ctypes 脚本同步更新，未执行。
- [x] N02 源码。PCL 与 aria2 共用 Request 的 Qt 执行状态。回退后的 429 等待和换源继续使用 Qt，外层 NetJob 重新启动才重选后端。待集中验证。

### 日志、截图与 Classic 工具栏
- [x] N05 源码。PasteUpload 改为 Type 和 RPC Sink，去掉最后一处 getReply 覆写。保留服务编号、确认、匿名化、首尾截断、特殊字符表单编码和 API 字段。GuiUtil、LogPage、OtherLogsPage 区分成功、取消和失败。文件选择新接口同步到资源、版本和世界页。
- [x] T09 源码。历史日志先拼接 gzip 字节再解码，处理空行和未换行的末行，切换到实时日志时释放页面模型。
- [x] U04 源码。截图操作按完整选区映射并固定路径，缩略图后台解码、主线程更新，移除旧 cpp MOC。保留关闭时的自定义工具栏设置。
- [x] U05 源码。Prism 删除了 WideBar 自定义菜单，Luna 保留自定义、旧配置及等宽开关，采用新版插入返回值，修正移除和共享动作生命周期。
- [ ] 以上条目均未构建或执行。集中验证 N05、N07、T09、U04、U05，尤其检查布局与页面重开、长日志及 gzip 边界。
- [x] N04 源码。内部调用已全部使用 Request，删除过渡 NetRequest.h 及 Meson 登记。请求独占 HeaderProxy，四处 Luna 原生调用改用 make_unique。旧 C++ 源码若直接包含 NetRequest.h 需要更新，Luna 对外 JSON API 未改动。
- [x] U03 源码第一步。分离 mods、coremods、nilmods，保留服务器 BaseInstance。列宽、顺序和排序使用稳定列名，模型和投影页保留翻译显示。关闭实例覆盖仅重新读取全局显隐。
- [ ] U03 仍需审阅 Image 合列后的旧表头映射、插件页及主题尺寸，集中验证旧布局迁移、隐藏列宽度、跨语言与多实例覆盖切换。
- [x] U03 插件页源码：纠正名称按日期、版本按来源排序的错位，将模组版本比较提至 Resource 供插件共用。只对 Enable 列按主题和字体调整复选框宽度；模型、投影页跳过。旧插件显隐键迁移与图标合列仍待处理，未执行验证。
- [x] P04 列表源码：文件名使用实际磁盘名搜索及排序，保留作者和描述过滤。普通资源增加版本列；模组、插件和自定义玩家模型保留自身解析。新增列置于旧列后。
- [ ] P04 后续：核对 API 与 NeoUI 元数据序列化和资源身份，回归同名文件、禁用后缀、无元数据、版本排序及旧表头状态。尚未构建或运行。
- [x] U03 旧布局读取源码：按 cb2a6215d 各页实际枚举在临时表头解码 Columns，按稳定列名转移顺序、排序和交互列宽。coremods、nilmods 首次读取可从原 mods 二进制布局迁移，不再共用后续写入。旧状态保留。
- [ ] U03 集中回归：使用旧版拖动后隐藏的列、降序、损坏状态和三页不同配置验证首次迁移与二次打开；另核对旧显隐键及跨语言场景。
- [x] U03 插件页移除没有图片数据的空列，保留旧表头解码中的 Image 占位。旧版 Provider 实际控制版本列，首次编辑显隐时保存独立版本键。仍需验证旧版隐藏版本后重开及切换覆盖。
- [x] U03 模组、数据包、资源包、材质包的缩略图改为名称列独立角色，原 DecorationRole 保留警告，沿用 Image 显隐键。待验证高 DPI、隐藏缩略图时警告、切换覆盖和旧列顺序。
- [x] P03/P04 解析回调源码：按当前行对象和任务票据检查迟到的成功与失败，保留 finished 清理及 parseFinished。模组查询不再插入缺失 ID，解析完成后通知整行。
- [ ] 集中验证：解析期间删除、同名替换、切换启用状态，确认旧结果不覆盖新详情、不移除新行，最后一次 parseFinished 后依赖图和 NeoUI 状态正确。
- [x] P03/P04 源码：在 rowsRemoved 和 rowsInserted 发出之前同步资源行索引，结束插入通知后重新核对对象再提交解析。待验证同步监听器查询和大批量删除成本。
- [ ] 线程审阅：现有析构等待全局线程池且处理事件。切换独立解析线程前需同时处理目录扫描任务捕获模型、任务线程归属与取消，不可直接移除等待。
- [x] P03/P04 同名资源替换按维护版交换共享指针，旧对象留在本轮扫描结果中。未变文件按刷新前后的真实 hasIssues 值比较。待回归：仅兼容性条件改变时警告出现与消失、同名替换后旧解析回调隔离。
- [x] P03 目录扫描构造路径：模型线程选择仅接收 QFileInfo 的函数指针，扫描不再捕获模型 this。覆盖 Mod、DataPack、ResourcePack、TexturePack、ShaderPack、Plugin、CustomPlayerModel、YesSteveModel、SchematicResource。尚未移除全局等待，仍需核对扫描任务本身的所有权、预更新失败和关闭期间的解析任务。
- [x] P03 扫描与预更新统一观察外层任务终态，扫描结果仍由内层提供。线程池按值持有任务，首次加载标记在成功应用结果后清除。待验证光影包迁移失败、排队刷新、重试和关闭期间任务释放。
- [x] P03 后续调整取代上述外层序列：目录扫描和光影迁移显式提交给各模型独立的单线程池，失败或取消跳过扫描并走结束处理；关闭不再等待全局线程池或重入事件循环。解析调度器在所属线程启动。
- [ ] 解析子任务仍需分离后台计算和模型写入，核查任务取消、迁移失败重试、并发关闭及无关下载不阻塞销毁。未构建或执行。
- [x] P03 模组解析源码：仅将使用临时 Mod 的 LocalModParseTask 投递至模型专属限并发池，排队取消跳过文件解析，关闭时清队列并等待本池。沿用模型线程票据检查、结果写入及 parseFinished。其他持有资源引用的解析器仍待分离。待集中验证多实例总并发、解析期间关闭和依赖刷新。
- [x] P03 光影包任务仅持有 QFileInfo，复用本模型扫描池验证临时对象。模型线程核对对象及票据后更新格式，取消优先于无效包失败。待验证目录、嵌套 ZIP、取消和同名替换，未构建。
- [x] P03 材质包：修正 ZIP 中 pack.png 解码成功后仍返回失败的问题，排队取消跳过解析，解析返回后优先处理取消。尚未切换工作线程：setImage 会创建 QPixmap 并写缓存，须先隔离 QImage 结果。待回归缓存淘汰重载、缺图、坏图和取消。
- [x] P03 材质包解析后续：扫描池使用文件快照，返回描述和 QImage，模型线程检查票据后再更新 QPixmap 缓存。基础验证跳过 ZIP 图片，保留同步缓存重载。待集中验证图片先于描述的 ZIP、目录、取消和同名替换。
- [x] P03 数据包和资源包共用文件快照解析，模型线程核对票据并写回格式上下限、描述和图片，沿用具体资源的版本映射。待验证目录及 ZIP 缺图、格式范围、关闭、替换和取消，未构建。
- [x] P03 调度收口：五种解析模型统一由 ResourceFolderModel 提交快照任务和关闭解析池，删除旧 ConcurrentTask 与重复调度重载。模组、数据包、资源包、材质包、光影包均按 NumberOfConcurrentTasks 和可用线程数限制每个模型的并发。同目录迁移先于扫描，模型写回保持有序。
- [ ] P03 集中验证：配置为 1 和大于 1 时对比五类解析的实际并发、跨模型总线程数和图片解码内存峰值，覆盖解析积压时刷新、同名替换、取消及关闭实例。未执行。
- [x] P03 解析池改为跨实例共享，按配置和 CPU 线程数取较小值（至少 1）。各模型只预提交一批，收到 finished 后补位；销毁时仅等待本模型运行中的解析，排队任务检查关闭标志。目录扫描仍独立于解析预算。待集中验证两个实例同时加载、关闭其中一个以及大目录与小目录交错调度。
- [x] P03 启停改名后作废旧票据并按新路径重新提交未完成解析。回调核对提交时 ID、路径、对象和票据；完成计数防重复，包解析成功登记 resolved，目录扫描取消走 emitAborted。仅源码修改。
- [ ] P03 回归：排队及运行时连续禁用再启用、重名改名和改名失败，确认旧失败不移除新行，检查 API resolved 和完成事件。继续审查仅删除或替换 Mod 时的依赖图生命周期。
- [x] P03 批量启停：运行中确认前记录对象和 ID，去重并在确认后整批核对，逐项重新定位，防止行移动或同名对象替换造成误操作。依赖提示及运行中确认返回后检查模型是否还在。仅源码修改。
- [ ] P03 集中回归：两类确认框打开期间删除前序行、替换同名目标、关闭实例；重复选择仅切换一次，检查 A→B→C、环依赖和仅删除时的计数及事件。
- [x] P04 更新锁第一步：Packwiz 读写 x-prismlauncher-lock-update，缺省 false；Resource 和 Luna 资源对象输出 lockUpdate，Classic 更新对话框按来源分组前过滤锁定资源。仅源码修改。
- [ ] P04 继续：模型落盘及失败处理、Classic 与 NeoUI 锁定和解锁、Modrinth 整合包导入默认锁定、其他批量更新入口。回归混合选择、全锁定、旧索引、重启回读、显式换版及写入失败。
- [x] P01/P04 Modrinth 整合包生成新模组索引时传入锁定标记，普通安装不强制锁定，同平台同项目重写继承已有锁。仅源码修改；已有元数据提前返回、写入失败及重启回读尚待核对。
- [x] P04 Packwiz 写入改为先验证再用 QSaveFile 提交，保留原文件名大小写；建目录移至任务执行期，写入失败经 Metadata::update 返回。EnsureMetadataTask 只在成功时回读，失败或取消不再把旧索引作为新结果。仅源码修改。
- [ ] P04 待验证：无效平台字段、只读目录、短写、提交失败均保留原索引且不发 metadataReady；覆盖 LunaPost、Modrinth、CurseForge 和旧文件名大小写差异。
- [x] P04 Classic 批量锁定/解锁：过滤选区映射回源模型，每行处理一次；写前比对磁盘来源、项目、版本和文件名，成功后才刷新元数据与行。全锁选区禁用更新，混选保留双向操作。补 Packwiz 只读访问器。未构建，待回归。
- [x] P04 锁定操作与整合包已有索引分支共用同一 TOML 读改写路径，保留未建模字段及第三方表；缺失、身份不匹配或写入失败时不更新内存。待验证嵌套扩展字段、失效索引和重复导入；不保证 TOML 注释及排版不变。
- [x] P04 Luna API 注册写操作 resource.set-update-lock，要求精确实例 ID、kind、资源内部 ID 和布尔 locked，世界数据包沿用 world。复用模型写入及 dataChanged；未运行。待核对 NeoUI 调用、事件转发、资源列表快照、更新计划生成及应用前二次检查。
- [ ] P04 更新锁回归：加载后外部反转磁盘锁，再请求缓存中的状态，应恢复磁盘值；索引删除或换项目则必须报错。模型改为先交由 Packwiz 核对，缓存不变时不重复发 dataChanged。仅源码审阅，待运行。
- [ ] P04 LauncherApiCatalog.cpp：计算资源指纹期间替换索引应跳过该项；检查后或下载时切换启用状态、增加旧名的另一状态副本，即使新版更名也应拒绝安装并保留原文件。已加源码检查，待运行。
- [ ] P04 Packwiz.cpp/.h、MetadataHandler.h、LauncherApiCatalog.cpp：直接替换索引与锁操作共用进程内互斥，持锁重读原索引 SHA-256，关闭读句柄后再替换并覆盖回滚阶段。待验证最后一次校验后并发加锁、索引读取失败、Windows 提交失败恢复；不提供跨进程互斥。
- [ ] P04 EnsureMetadataTask.cpp：初筛改用值快照，避免就绪或失败时删除正在遍历的条目；单个和批量哈希回调绑定父任务。待验证混合已有索引、无效资源、写锁失败及哈希期间父任务销毁，另查取消时断开全部信号的问题。
- [x] P04 Luna 更新计划：已锁定的索引记录为 update-locked，不发版本查询；应用预检、逐项下载前和暂存完成后检查磁盘锁与原有指纹。仅源码修改，待回归计划生成后加锁、下载期间加锁及禁用文件。
- [x] P04 NeoUI PCL 资源页使用 resource.list 返回的精确 id 和 metadata 筛选批量锁定/解锁目标，详情显示锁状态；写入后主动重读并汇总失败。待验证混选、切换实例与订阅事件，以及其他主题。
- [ ] P04 EnsureMetadataTask：版本查询成功才进入项目查询，项目查询成功才结算剩余资源；取消保留父任务监听。待核对两个阶段的失败和取消、状态回调内取消、只发一次 finished 及逐资源失败事件。
- [ ] P04 ResourceUpdateDialog.cpp 依赖 metadataFailed 处理后备平台。EnsureMetadataTask.cpp 两阶段查询失败时先取出未决项逐个通知，再转发原错误；回调内取消则停止通知。待测部分已有元数据、空错误消息、后备平台重试和回调取消。
- [ ] P04 ResourceUpdateDialog.cpp：两平台共用入队逻辑，回调按值捕获重试表，ID 缺失时不擅自切换平台，首选和后备任务信号绑定窗口。待测关闭窗口、资源改名、按项选择重试及首选查询失败后队列是否继续。
- [ ] P04 Classic 元数据队列：SequentialTask::subTaskFailed 立即失败，改用并发度 1 的 ConcurrentTask，哈希先于查询，平台失败仍调度后备批次。仅在后备批次结束且有逐项结果时接受聚合失败。待测首选失败后备成功、部分哈希失败、双平台失败、取消与跳过；下载和安装队列不变。
- [ ] P04 Classic 首轮按平台并行：Modrinth 与 Flame 平分哈希预算，单平台用满预算，配置小于 1 按 1；各平台内部哈希后查询，首轮全部结束再执行备用批次。待测预算 0/1/3、两平台交错失败、取消和备用任务去重。仅源码调整。
- [ ] P04 EnsureMetadataTask.h/.cpp 与 ResourceUpdateDialog.cpp：批量任务构造时接收哈希并发数，窗口不再向下转型修改内部任务；默认读取全局设置且至少启动一个任务。待测非窗口调用方、空批次及配置为零时的进度和取消。
- [ ] P04 补充路径 launcher/minecraft/mod/MetadataHandler.h：两份基线 CSV 均未列出，本轮为更新锁新增内联接口，随 Packwiz.cpp/.h 核对原子替换、写入结果与调用方；不修改基线文件集合。
- [ ] P04 ResourceUpdateDialog.cpp/.h：下载任务按具体树行登记，不再以显示名为键。待测同名资源、同名依赖、反选与列表排序后仍执行正确任务。
- [ ] P04 ResourceUpdateDialog.cpp/.h：上游改用 MinecraftInstance，但 Luna 的 ServerInstance 也复用模组页且不继承 MinecraftInstance。保留 BaseInstance 入口，分别读取客户端组件与服务端配置版本，不明版本时在写元数据前中止。待测客户端缺组件、服务端版本及服务端页面入口。
- [ ] P04 服务端入口已在源码接通：ModFolderPage::updateMods 根据实例类型取加载器，GetModDependenciesTask 分别读取客户端组件和服务端配置，去掉客户端强转；缺失版本不发依赖查询。待测服务端更新、服务端下载含依赖、未配置加载器及客户端兼容加载器；空模组列表另待回归。
- [ ] P05 发布通道按 Classic 规则接通：设置页持久化，模组页菜单可一次性覆盖，浏览页只改变预选。Modrinth 向镜像发送通道字段并校验返回，CurseForge 先按通道过滤再沿用加载器和日期排序。Luna API 缺省读取同一设置，显式空数组表示不限；保留现有计划、事件、锁及回滚路径。待构建及运行回归。
- [ ] P06 同名任务绑定已做源码修复，单独跟踪排序、反选及实际下载目标的回归。
- [ ] Windows Pixi debug 初次编译复用了 C++20 缓存，在 Result.h 的 std::expected 处失败。已按 Pixi debug 配置执行清理重建；不得把 Qt 生成或配置成功视作完整编译通过。
