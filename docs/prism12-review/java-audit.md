# Java 发现与版本解析审计

基线 B = `9a9e8573a`，上游 U = `9119acc19`，Luna L = `cb2a6215d`。以下路径相对 `launcher/java/`，两列分别与 B 比较，决策应用在 L。下载子目录只核对边界，不改安装流程。

| 文件 | U 相对 B | L 相对 B | 决策 |
| --- | --- | --- | --- |
| `JavaChecker.cpp` | 进程信号排队、启动错误详情、所有权重构 | Windows 优先同目录 java.exe，缺失 JavaCheck.jar 时报告失败 | 移植四个排队连接和启动错误详情，保留 Luna 路径。完成时读尽剩余输出，迟到的读取检查空指针。仅 FailedToStart 在 error 中结束，崩溃和超时杀进程由 finished 结束，避免重复完成。不再打印整份环境。 |
| `JavaChecker.h` | unique_ptr 和成员更名 | 同 B | 保留 Luna 的 QProcessPtr 和 Result（默认 Errored），不要求所有权重构。 |
| `JavaInstall.cpp` | 比较时用指针 dynamic_cast 代替捕获 bad_cast | 同 B | 已移植两处指针检查。Java 安装项使用专用比较，异类继续回退到 BaseVersion，不再通过异常分派。 |
| `JavaInstall.h` | 同 B | 同 B | 无改动。 |
| `JavaInstallList.cpp` | 列表销毁保护、回调上下文、主版本角色、加载接口 | 托管扫描可追加自定义路径并去重 | 保留 Luna 分支和顺序；结果连接绑定任务，回写检查弱指针，列表销毁也能结束任务。按现有 JavaMajorRole 返回主版本字符串。 |
| `JavaInstallList.h` | getLoadTask(bool) 和 isLoaded() const | includeCustomVersions 参数和状态 | 保留 Luna 构造与覆盖签名，用 QPointer 跟踪列表，不假设列表与任务谁先销毁。 |
| `JavaMetadata.cpp` | Result 传播、比较重构，最终仍宽松读取版本字段 | 同 B | 不改。version 存在时仍要求对象；name 缺省为空串，major/minor/security/build 缺省为 0，不引入中间提交的强制字段。 |
| `JavaMetadata.h` | parseJavaMeta 返回 Result<MetadataPtr> | 同 B | 保留 MetadataPtr，等待 JSON 接口及调用方同步。 |
| `JavaUtils.cpp` | Windows 头移入实现、macOS 宏、按主版本读取固定路径 | 扩展环境变量发现、自定义路径管理及候选合并 | 移植平台隔离，已定义 WIN32_LEAN_AND_MEAN 时也包含 windows.h。保留注册表、JAVA_HOME 及数字后缀匹配、自定义路径与原有去重；不引入固定路径策略。 |
| `JavaUtils.h` | 注册表参数改用标准整数、增加固定版本 API | 自定义路径接口 | 用 std::uint32_t 和 cstdint 替代公开的 DWORD 和 windows.h；保留 Luna 接口。 |
| `JavaVersion.cpp` | 同 B | 同 B | 旧式 1.x 与现代版本正则、预发布比较均无需移植。 |
| `JavaVersion.h` | 同 B | 同 B | 保留现有字段和 major()。 |
| `download/ArchiveDownloadTask.cpp` | Request、连接上下文、归档错误详情 | 镜像回退及进度传递 | 属下载模块，保留 L，连接上下文可由下载负责人单独处理。 |
| `download/ArchiveDownloadTask.h` | 同 B | 同 B | 无改动。 |
| `download/ManifestDownloadTask.cpp` | Request、连接上下文和 requireDocument | 清单及文件镜像回退 | 运行时文件清单不是 Java 版本解析，保留 L。 |
| `download/ManifestDownloadTask.h` | 同 B | 同 B | 无改动。 |
| `download/SymlinkTask.cpp` | 文件链接进度连接绑定上下文 | 同 B | 安装阶段，留给下载负责人。 |
| `download/SymlinkTask.h` | 同 B | 同 B | 无改动。 |

## 跨模块待办

### PCL 原生取消边界（源码审阅，未运行）

- `libraries/PCL.Download/Exports.cs:196`：BatchAbort 经 AbortTask 直接调用 handle.Loader.Abort()。ReleaseTask（139）只从 Tasks 移除句柄并释放 Done，不等待写入退出。BatchWait（193）走 WaitForTask，需继续核对 Done 由谁设置。
- `libraries/PCL.Download/Loaders/LoaderDownload.cs:208`：先在 LockState 内写 Aborted，再调用 _cts.Cancel()。文件任务另在第 86 行经过 Task.WhenAll。不能以状态 3 或 Abort 返回作为工作线程已退出的证据。
- `launcher/net/PclDownloadBatchTask.cpp`：手动取消和停滞超时都紧接 abortBatch 调用 complete(false)，随后释放句柄。两条路径需保留不同的终止原因，等工作完成信号后才能允许上层清理或重试。
- `launcher/net/NetJob.cpp`：abort 的子任务返回值代表请求是否受理，不能替代批次退出通知。与 ConcurrentTask、Java 安装失败清理联合核对，禁止在 UI 线程阻塞等待。合入后需观测取消期间最后一次文件写入、句柄释放、终态和安装目录清理的实际顺序。

PCL 批次进度：updateFiles 入口及同步信号回调后核对结束标记和批次号，避免收尾期间继续发布旧速率；complete 释放前清除批次号。PclDownloadLibrary.cpp 的 abortBatch 与 releaseTask 仅转发 C 接口调用，不能据此认定原生写入已经结束。单文件代理 finishBatchProxy 已有自身幂等判断。原生取消时序及异步回调仍待审阅验证。

PclDownloadBatchTask.cpp：updateFiles 在原生状态 5 时可先结束单个文件。complete 只结束未完成的代理，整批成功仍取决于每个文件的最终状态，保留已成功文件及已失败的校验结果。abortBatch 后立即 complete(false) 是否先于实际写入停止，仍需核对原生库的停止和释放语义。未运行验证。

NetJob.cpp 重试弹窗：在 open 前安装单次决定回调，任务 finished 或销毁时先断开该决定再关闭仍可见的弹窗。避免旧窗口在同一任务再次运行后重试或终止新下载。需在合入后验证用户接受、拒绝、等待期间取消及重启路径；此变更不代表 PCL 委派任务已同步收尾。

NetJob.cpp 取消边界：未运行时不再移动排队项；子任务同步结束父任务后不再重复发终态，重试对话框关闭时检查运行状态。仅此检查不能保证同一对象重启后旧回调无效，也不能证明 PCL 委派工作已停止。需继续核对 ConcurrentTask、PCL 批次寿命和取消完成时序，未运行验证。

ArchiveDownloadTask.cpp：取消期间保留子任务局部引用，父任务未运行、无阶段或子任务不支持取消时返回 false，实际终态继续由子任务事件转发。NetJob 的队列取消与 PCL 委派路径还需单独核对；不能从 canAbort 推断底层已终止。

ManifestDownloadTask.cpp/.h：清单与文件两个阶段共用 startStage，转发失败、取消、进度、步骤和状态。父任务仅请求子任务取消，不再无条件发 aborted。校验后的 files 对象直接交给下载阶段。待验证 NetJob 拒绝取消、异步取消、切换阶段和重新执行；未启动构建或测试。

下载阶段增量：ArchiveDownloadTask.cpp 解压成功进度由 succeeded 发出且早于父任务成功，避免 finished 将失败或取消改写为成功；保留 Luna propagateStepProgress。ManifestDownloadTask.cpp 用 Result 校验根对象及 files，保留清单和文件两级镜像回退及校验，不记录完整响应。两个下载完成回调、权限设置和 SymlinkTask.cpp 进度均绑定接收对象。Request 工厂、归档详细错误及取消快照仍需整合。未运行验证。

L04 快照：JavaUtils::pinnedJavaPaths 返回 Result<QJsonObject>，替代逐行 getPinnedPath。AutoInstallJava 按一次读取的映射遍历兼容版本；Classic 加载、冲突后重读和保存回读各使用独立快照。保存前仍拒绝解析错误及非字符串值，不把坏配置当空映射写回。未运行验证。

F01 / L04：JavaMetadata.h 和 .cpp 改用 Result<MetadataPtr>，checksum 与 version 仅在存在时要求对象，子字段仍可省略。OneSixVersionFormat.cpp 在追加前检查结果，暂在旧异常边界附加文件名和运行时下标。后续统一 Json::requireObject 和版本文件 Result 传播后移除该转换。比较运算改用指针分派。尚未构建或运行验证。

L04 Classic 同主版本冲突：比较加载值、编辑值与保存前最新值。编辑已被其他客户端应用时跳过写入；冲突默认保留最新值，用户明确选择覆盖后重读，避免提示期间其他版本的更新丢失。未运行验证。NeoUI 提交端的原子比较仍需在后端处理。

L04 Classic 并发编辑：JavaSettingsWidget.h 保存加载基准；.cpp 只合入相对基准修改的版本，提示框关闭后重读配置，不改动未编辑的版本或非字符串异常映射。待回归：Classic 编辑 17、NeoUI 先保存 21 后 Classic 应用，检查两者均保留；无改动保存不得发出固定路径事件。尚未覆盖同一主版本的并发冲突。

L04 连续保存：PinnedJavaPaths.vue 先核对 settings.set 回传的键和值，在父页面刷新前使用确认值。切换 scope 时清空草稿并忽略旧请求结果。待合入后验证连续修改 17 和 21、保存中切换实例、回传不一致及乱序刷新。

NeoUI L04：通用 JavaPanel 和 PCL 全局 PclSetupPage 接入共享 PinnedJavaPaths.vue。只编辑指定主版本，清空删除对应键，其他版本沿用最新设置快照。解析异常不写入，保存失败保留草稿。主题专用界面、国际化、检测选择器与保存事件回放仍需核对。

L04 设置分组：launcher/cli/OperationService.cpp 与 neo-ui/src/settings-schema.ts 均将 PinnedJavaPaths 归入 Java。存储保持全局 JSON 字符串，不能将其作为单个可执行文件路径。仍需核对各主题呈现、按版本编辑、清空与保留未知主版本，以及 API 写入和事件回传。

后续移植 L04：Application 已注册 PinnedJavaPaths，JavaUtils 提供主版本及路径查询，AutoInstallJava 在有效手动覆盖之后、本地扫描之前解析固定路径。Classic JavaSettingsWidget.cpp、.h、.ui 已接入全局浏览、按主版本检测和无效路径提示；实例页不写全局映射，保留 Luna 内存监听和设置锁。此记录更新下表及前述初审时的固定路径待办，NeoUI、API 和运行验证仍待完成。

- `launcher/BaseVersionList.h` 在 L 已有 JavaMajorRole，但虚函数仍为 getLoadTask() 和非 const isLoaded()。刷新接口需连同基类、派生类及调用点一起迁移。
- `abc9625ef` 的 PinnedJavaPaths 需要设置注册、选择界面和启动时选取逻辑共同支持，并明确实例覆盖与自定义 Java 的优先级。仅提供角色数据，不启用固定版本。
- `parseJavaMeta` 的 Result、TRY_INTO 与 Json::requireObject 及上层错误处理一起迁移。下载侧另需 Net::Request、Json::requireDocument 和 MMCZip::collectFiles 的错误返回契约，迁移须保留 Luna 镜像回退。

## 验证边界

仅静态核对三版差异、接口及变更范围。未构建或运行测试。后续验证 Windows 注册表与环境变量、自定义目录去重、javaw 回退、macOS 编译、快速开关设置页、启动失败与超时各只完成一次、末尾输出完整，以及 1.8、现代 EA 和缺少 name/build 的元数据样例。
