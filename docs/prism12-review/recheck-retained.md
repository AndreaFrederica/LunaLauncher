# Prism 12「保留」项逐文件复核

**范围**：`luna12-integration`，检查时 HEAD `41c04d04b`，实际读取工作区（包括未跟踪文件）。筛选 `build-meson-webui-release/prism12-decisions.csv` 的 `决策=保留`，共 61 项：22 个 .cpp、36 个 .h、3 个 .ui。包含测试及图标提供器代码，不含图标资源、主题、资源清单、构建和 CI。未改 CSV。

**方法**：分别读取 `11.0.2`（`9a9e8573a`）、`9119acc19` 与当前路径，按文本行忽略换行格式比较。+/− 为前两者按 Python SequenceMatcher（autojunk=False）统计的新增/删除行，缺失按空文件计；不是 Luna 改动量。链接定位当前证据行。「本地差异」20 项、「同 11」37 项、「同 12」2 项、「本地新增」2 项。源码一致不代表整个调用链行为一致。

**复核后状态**：已补 7，保留 33，联动 16，适配 3，改判 2。原待补 6 项（含 JVisualVM）和配套 IPC 头已修改。「联动」需与关联接口或产品行为一起决定；「适配」已有本地实现；「改判」表示 CSV 记录过时。仅静态核对，未编译、未运行。

- 6 项代码修订与剩余边界见文末；表中「已补」指已写入工作区，不表示运行验证通过。
- 不应整体回退 McClient 的编码修正，也不应仅换服务器多选表单。EditableLabel 两项应从「保留旧入口」改为「已适配」。
- **另行授权的二维码改动**：[MSALoginDialog.cpp](../../launcher/ui/dialogs/MSALoginDialog.cpp#L153) 的 `paintQR` 按上游用 `Handle<QRcode, QRcode_free>` 管理编码结果，移除末尾手动释放。保留空值检查、编码参数、尺寸和绘制循环。未执行登录或扫码。

## 基础组件与实例任务

| 工作区文件与定位 | 上游 +/− | 当前 | 判断 | 对照与处理依据 |
|---|---:|---|---|---|
| [launcher/ApplicationMessage.cpp](../../launcher/ApplicationMessage.cpp#L42) | +4/−4 | 本地差异 | 已补 | 改用字节数组 requireObject 和 Result，先清空旧状态，校验命令与参数后一次发布。坏 JSON、非对象、非字符串参数均不留下可执行命令。Application.cpp 未改，调用方仍忽略返回值，见下方边界。 |
| [launcher/ApplicationMessage.h](../../launcher/ApplicationMessage.h#L14) | +4/−2 | 本地差异 | 已补 | 声明与实现同步为 Result<> parse 和 const serialize，保留 command/args 格式；旧调用忽略返回也不会执行半解析的命令。 |
| [launcher/BaseInstaller.h](../../launcher/BaseInstaller.h#L29) | +0/−44 | 同 11 | 保留 | 上游删除安装器基类。当前 `BaseInstaller.cpp:22–52` 仍定义补丁目录、安装和移除方法；没有证据需要单删声明。若清理，应连同实现和引用一并处理。 |
| [launcher/Exception.h](../../launcher/Exception.h#L42) | +0/−52 | 同 11 | 保留 | 上游移除异常基类。当前 FS、JSON 和 McClient 仍有抛出或捕获，`cause()` 用于用户错误；Result 与异常并存时不能删除。 |
| [launcher/FastFileIconProvider.cpp](../../launcher/FastFileIconProvider.cpp#L32) | +8/−10 | 同 11 | 保留 | 上游显式包含 QFileInfo、去 Qt 6.4 前分支并初始化枚举。当前目录/文件及链接/普通四条路径都赋值，现代 Qt 仍识别 alias 和 shortcut；非图标资产，纳入审查。 |
| [launcher/FileIgnoreProxy.cpp](../../launcher/FileIgnoreProxy.cpp#L306) | +8/−16 | 同 11 | 保留 | 上游简化列过滤、路径命中表达式并检查写入 Result。当前仍排除第 2、3 列；`FileSystem.h:62` 写入返回 void，捕获 Exception 才与本地契约匹配。 |
| [launcher/GZip.cpp](../../launcher/GZip.cpp#L100) | +1/−1 | 同 11 | 保留 | 上游改 auto 跟随 qMin 的类型。这里只决定初始缓冲区，非负长度上限 16，后续另行增长；不能把类型改动当成大文件压缩修复。 |
| [launcher/InstanceCopyTask.cpp](../../launcher/InstanceCopyTask.cpp#L81) | +30/−41 | 本地差异 | 已补 | 进度重置与增量回任务线程，等待提权完成后检查全部结果；取消后等待工作结束才清理。符号链接清单读、断链、写失败均报错，临时实例受 RAII 管理。UUID 机制未照搬，见下方。 |
| [launcher/InstanceImportTask.h](../../launcher/InstanceImportTask.h#L51) | +7/−6 | 本地差异 | 联动 | 上游构造要求 trustedSource，并调整枚举底层类型及成员名。本地保留额外 loader 构造、交互、嵌套压缩包、PCLPlain 和原版来源；没有同等信任参数，需追踪所有来源到实际导入策略，不能默认为可信。 |
| [launcher/InstancePageProvider.h](../../launcher/InstancePageProvider.h#L52) | +16/−17 | 本地差异 | 保留 | 上游将入口收窄为 MinecraftInstance，直接构造客户端页面。Luna 还分派服务端控制台、插件和设置，并注册来源、模型等扩展页；整体替换会丢失入口。 |
| [launcher/LibraryUtils.cpp](../../launcher/LibraryUtils.cpp#L144) | +22/−21 | 本地差异 | 适配 | 上游用 Result 跳过损坏的 Vulkan 层配置，并延长 dlopen 字节串生命周期。本地 111–134 捕获异常继续，具名 QByteArray 跨过 dlopen，decodeName 处理回读；不回退为临时指针。 |
| [launcher/LoggedProcess.cpp](../../launcher/LoggedProcess.cpp#L117) | +1/−1 | 同 12 | 已补 | 按上游在 FailedToStart 的 Fatal 消息插入 errorString()，保留原日志等级与退出处理；需验证不存在的程序和权限错误。 |
| [launcher/LoggedProcess.h](../../launcher/LoggedProcess.h#L86) | +0/−1 | 同 11 | 保留 | 上游删除未用布尔字段。当前初始化 false，未见 LoggedProcess.cpp 读写；不影响终止语义，可随类清理，和启动诊断无依赖。 |
| [launcher/MTPixmapCache.h](../../launcher/MTPixmapCache.h#L19) | +55/−47 | 本地差异 | 已补 | 三类包装宏按返回类型初始化为 -1、false 或空 Key，实例缺失直接回退，销毁时清除注册指针；按接收者线程选择直接或阻塞排队调用。未改变缓存扩容策略。 |
| [launcher/NullInstance.h](../../launcher/NullInstance.h#L61) | +0/−1 | 同 11 | 保留 | 上游删 Null 类型名；当前 `BaseInstance.h:229` 仍为纯虚函数。删除该覆盖会使占位实例缺失实现。 |
| [launcher/QObjectPtr.h](../../launcher/QObjectPtr.h#L49) | +2/−2 | 同 11 | 联动 | 上游对构造参数使用转发引用与 forward。本地按值再传左值，仍保留 QObject 的共享删除策略，但不支持部分只移类型；迁移前核对显式模板实参和左值调用。 |
| [launcher/QVariantUtils.h](../../launcher/QVariantUtils.h#L45) | +0/−69 | 同 11 | 保留 | 上游删除公共转换模板并放进 INI 测试。当前 `tests/INIFile_test.cpp:12` 仍包含该头；保留单一定义，不同时复制模板。 |

## Java、账号、资源和工具

| 工作区文件与定位 | 上游 +/− | 当前 | 判断 | 对照与处理依据 |
|---|---:|---|---|---|
| [launcher/java/JavaChecker.h](../../launcher/java/JavaChecker.h#L37) | +5/−3 | 同 11 | 联动 | 上游将进程改为 unique_ptr 并重命名计时器。当前 shared_qobject_ptr 和 killTimer 与 JavaChecker.cpp:85、109–116、141–144 的排队连接、15 秒超时和 reset 配对；仅换头会破坏实现。 |
| [launcher/minecraft/auth/AccountList.cpp](../../launcher/minecraft/auth/AccountList.cpp#L817) | +25/−32 | 本地差异 | 已补 | 后台出队复查 shouldRefresh；显式请求去重、置顶、跳过过期判断，移除账号不残留标记。活动结束恢复队列，取消同失败清理；保留原 JSON 对象校验并更正错误提示，不替换 Yggdrasil 与快照逻辑。 |
| [launcher/minecraft/auth/Parsers.cpp](../../launcher/minecraft/auth/Parsers.cpp#L292) | +42/−119 | 本地差异 | 联动 | 上游对认证响应统一校验对象、改 const 输入，Mojang profile 返回 Result 并删除 rollout。当前 Parsers.h:16–18 仍用 bool 和可变引用，304、345 走可抛的对象解析；需连同失败传播与调用方复核，尤其异常结构的 profile/纹理。 |
| [launcher/minecraft/mod/DataPack.cpp](../../launcher/minecraft/mod/DataPack.cpp#L170) | +4/−4 | 同 11 | 联动 | 上游图像改为等比完整适配、筛选改 const 引用、排序改 PackFormat 并调整翻译上下文。本地 `Resource.h:72,149` 和 DataPack.h:66 要求旧枚举与按值签名。非方形封面的显示差异仍在，可单独比较。 |
| [launcher/minecraft/mod/ModDetails.h](../../launcher/minecraft/mod/ModDetails.h#L143) | +3/−20 | 本地差异 | 联动 | 上游加入 ModLoaderType loader 并使用隐式复制。Luna 另有结构化依赖及兼容列表，保留手写复制；未见同名 loader 字段。若接入，生产、复制和消费都须覆盖，不能只加成员。 |
| [launcher/minecraft/mod/ResourcePack.h](../../launcher/minecraft/mod/ResourcePack.h#L21) | +0/−3 | 同 11 | 保留 | 上游去 Q_OBJECT、显式 parent 构造和直接 Resource 包含。当前仍继承 DataPack，并将 parent 传给基类；保留 Qt 元对象与父子所有权。 |
| [launcher/minecraft/mod/ShaderPack.h](../../launcher/minecraft/mod/ShaderPack.h#L50) | +0/−4 | 同 11 | 保留 | 上游移除元对象、Ptr 和 parent 构造。当前 Ptr 指向 Resource，构造仍传 parent；本地资源体系未整体去 QObject，不单删。 |
| [launcher/minecraft/mod/TexturePack.cpp](../../launcher/minecraft/mod/TexturePack.cpp#L46) | +1/−1 | 同 11 | 联动 | 上游缩放到 64×64 时改为 KeepAspectRatio。本地按填满目标缩放，长边可能大于 64；和 DataPack 同步评估宽图、竖图，不属于接口迁移。 |
| [launcher/minecraft/mod/TexturePack.h](../../launcher/minecraft/mod/TexturePack.h#L36) | +0/−4 | 同 11 | 保留 | 上游删 Q_OBJECT、Ptr 和构造。当前 Resource 父对象构造和别名仍有效；封面缩放差异独立于类声明。 |
| [launcher/minecraft/mod/WorldSave.h](../../launcher/minecraft/mod/WorldSave.h#L37) | +0/−4 | 同 11 | 保留 | 上游删 Qt 元对象、资源共享别名和 parent 构造。本地 33–37 行仍按 Resource 生命周期管理；只读核对，不由此推断世界读写迁移状态。 |
| [launcher/net/NetUtils.h](../../launcher/net/NetUtils.h#L24) | +16/−0 | 本地差异 | 联动 | 上游增加 isServerError，覆盖 503、内部错误和访问拒绝等。当前未见该帮助函数或同名调用；若吸收应区分暂时故障和永久拒绝，不能直接把整个集合当重试条件。 |
| [launcher/news/NewsChecker.h](../../launcher/news/NewsChecker.h#L85) | +4/−4 | 本地差异 | 保留 | 上游调整 feedUrl、失败槽参数并初始化状态。当前 NewsChecker.cpp:44、115 与共享网络对象及按值失败槽一致；m_loadedNews 未初始化但未见读取，建议删除或初始化后再使用。 |
| [launcher/tools/JVisualVM.cpp](../../launcher/tools/JVisualVM.cpp#L27) | +3/−3 | 本地差异 | 已补 | 先登记再 start；FailedToStart 带系统原因中止，崩溃先清状态再发信号，忽略旧进程回调，防重复启动；路径须为可执行文件，名称匹配不区分大小写。 |

## Classic Java 与实例页

| 工作区文件与定位 | 上游 +/− | 当前 | 判断 | 对照与处理依据 |
|---|---:|---|---|---|
| [launcher/ui/java/InstallJavaDialog.h](../../launcher/ui/java/InstallJavaDialog.h#L35) | +3/−4 | 同 11 | 联动 | 上游构造改收 MinecraftInstance，重命名容器与按钮。本地 BaseInstance 接口更宽，保留原成员与实现；不应只改声明或强转调用方。 |
| [launcher/ui/java/VersionList.cpp](../../launcher/ui/java/VersionList.cpp#L36) | +3/−3 | 本地差异 | 保留 | 上游向元数据任务透传 forceReload，并给 isLoaded 加 const。复核期间工作区已同步该签名，38 行在线 loadTask 已透传 forceReload，另保留 data 的边界检查。本次仅核对。 |
| [launcher/ui/java/VersionList.h](../../launcher/ui/java/VersionList.h#L33) | +2/−2 | 同 12 | 保留 | 上游新增默认参数及 const 覆盖。复核期间工作区已与上游一致，`BaseVersionList.h:66,70` 也已同步；保留当前签名。本次仅核对。 |
| [launcher/ui/pages/instance/DataPackPage.h](../../launcher/ui/pages/instance/DataPackPage.h#L47) | +2/−2 | 同 11 | 保留 | 上游构造改为 MinecraftInstance，弱指针改指通用下载窗。本地 DataPackPage.cpp:72 实例化专用 DataPackDownloadDialog；保持 BaseInstance 入口与 QPointer 生命周期。 |
| [launcher/ui/pages/instance/InstanceSettingsPage.h](../../launcher/ui/pages/instance/InstanceSettingsPage.h#L51) | +2/−1 | 本地差异 | 适配 | 上游打开全局设置前调用 apply 并加设置锁。当前由 coordinateRefresh 与 canWriteSettings 协调，MinecraftSettingsWidget.cpp:419–431 保存时持锁；不是同一触发点，仍需验证全局设置打开时未保存草稿。 |
| [launcher/ui/pages/instance/ManagedPackPage.h](../../launcher/ui/pages/instance/ManagedPackPage.h#L89) | +15/−18 | 同 11 | 联动 | 上游加 updateFromUrl、trusted 参数并改任务成员名。当前 .cpp:367、386 已能传自定义 URL，但仍使用旧签名和 m_fetch_job；并不等于统一入口或信任传播已落地。 |
| [launcher/ui/pages/instance/ManagedPackPage.ui](../../launcher/ui/pages/instance/ManagedPackPage.ui#L144) | +13/−0 | 同 11 | 联动 | 上游新增固定尺寸 updateFromUrlButton；本地表单无该控件。若需要独立 URL 按钮，须与槽、来源判断和导入任务一并接入，不单插空按钮。 |
| [launcher/ui/pages/instance/McClient.cpp](../../launcher/ui/pages/instance/McClient.cpp#L55) | +93/−80 | 本地差异 | 适配 | 上游将编解码移到匿名空间并用 Result。当前 54–60、69–73 捕获解码异常；110 行保留低 7 位，165–167 用 UTF-8 字节数，优于该快照的取反掩码与 QString 长度。不要整文件回退；分段到达的 VarInt 仍需验证。 |
| [launcher/ui/pages/instance/McClient.h](../../launcher/ui/pages/instance/McClient.h#L23) | +1/−12 | 同 11 | 保留 | 上游移除私有静态编解码声明，压缩状态枚举排版。当前 .cpp 仍定义 McClient::readVarInt、writeString 等成员，状态仍分 Waiting/GotLength/Finished；头须跟实现。 |
| [launcher/ui/pages/instance/OtherLogsPage.h](../../launcher/ui/pages/instance/OtherLogsPage.h#L49) | +0/−2 | 同 11 | 保留 | 上游只删前置声明。当前保留声明本身不分配 watcher，也不改变日志监听生命周期；可作无行为清理。 |
| [launcher/ui/pages/instance/ServersPage.h](../../launcher/ui/pages/instance/ServersPage.h#L64) | +3/−8 | 本地差异 | 保留 | 上游改用 selectionChanged，删除宽栏设置并收窄实例类型。当前 .cpp:605–610、686、749–761 依赖当前行、移除修正及宽栏状态，另有暂停、重载和锁下保存；多选需整体重做操作语义。 |
| [launcher/ui/pages/instance/ServersPage.ui](../../launcher/ui/pages/instance/ServersPage.ui#L42) | +1/−1 | 同 11 | 保留 | 上游改 ExtendedSelection。当前仍单选，和 currentChanged、rowsRemoved 及单目标操作一致；不能单切 UI 造成多选但只处理一行。 |
| [launcher/ui/pages/instance/ShaderPackPage.h](../../launcher/ui/pages/instance/ShaderPackPage.h#L66) | +1/−1 | 同 11 | 保留 | 上游将 QPointer 统一为 ResourceDownloadDialog。本地 ShaderPackPage.cpp:86、250 使用专用 ShaderPackDownloadDialog，两个创建点应与成员一致。 |
| [launcher/ui/pages/instance/TexturePackPage.h](../../launcher/ui/pages/instance/TexturePackPage.h#L70) | +2/−2 | 同 11 | 保留 | 上游简化 shouldDisplay 覆盖、统一下载窗。本地 texturepacks 特征条件不变，TexturePackPage.cpp:95、258 仍构造专用窗口，保留弱引用。 |

## Classic 整合包与创建页

| 工作区文件与定位 | 上游 +/− | 当前 | 判断 | 对照与处理依据 |
|---|---:|---|---|---|
| [launcher/ui/pages/modplatform/CustomPage.cpp](../../launcher/ui/pages/modplatform/CustomPage.cpp#L49) | +95/−65 | 本地差异 | 联动 | 上游更换复选信号、移动版本指针，建议名加入所选加载器并设置默认图标。当前 231–247 分原版、特殊加载器和普通加载器；若改善建议名，须保留专用创建任务和用户自定义名。 |
| [launcher/ui/pages/modplatform/CustomPage.h](../../launcher/ui/pages/modplatform/CustomPage.h#L54) | +11/−11 | 同 11 | 保留 | 上游新增 selectedLoaderName 并重命名 initialized/dialog/ui 等。当前实现仍使用旧成员；若只移植建议名应同步添加帮助函数及定义。 |
| [launcher/ui/pages/modplatform/atlauncher/AtlFilterModel.h](../../launcher/ui/pages/modplatform/atlauncher/AtlFilterModel.h#L26) | +1/−1 | 同 11 | 保留 | 上游仅将 ATLauncher 过滤器父对象默认值换成 nullptr。当前仍为可空 QObject*，筛选和排序逻辑未变。 |
| [launcher/ui/pages/modplatform/atlauncher/AtlOptionalModDialog.ui](../../launcher/ui/pages/modplatform/atlauncher/AtlOptionalModDialog.ui#L52) | +14/−9 | 同 11 | 联动 | 上游换 QTreeView 并显式设置交替行、排序、无根装饰、末列不伸缩。当前 ModListView.cpp:27–29、44 已设置这些属性，另有拖放和按列宽度策略；换控件前要核对勾选列与拖放。 |
| [launcher/ui/pages/modplatform/atlauncher/AtlPage.cpp](../../launcher/ui/pages/modplatform/atlauncher/AtlPage.cpp#L65) | +0/−1 | 同 11 | 联动 | 上游移除版本下拉父窗 300 高度上限。本地仍沿 view()->parentWidget() 限高；应与 FTB、旧 FTB 一并在长列表和高 DPI 下比较弹窗尺寸。 |
| [launcher/ui/pages/modplatform/ftb/FtbFilterModel.h](../../launcher/ui/pages/modplatform/ftb/FtbFilterModel.h#L27) | +1/−1 | 同 11 | 保留 | 上游只现代化 FTB 过滤器默认父对象写法。当前 Q_NULLPTR 与空父对象语义一致，无筛选行为差异。 |
| [launcher/ui/pages/modplatform/ftb/FtbPage.cpp](../../launcher/ui/pages/modplatform/ftb/FtbPage.cpp#L64) | +2/−2 | 同 11 | 联动 | 上游解除下拉限高，并先保存 QVariant 再取 Modpack。本地仍限高、直接 value 提取，未见保存临时对象引用；可见差异主要是弹窗高度。 |
| [launcher/ui/pages/modplatform/import_ftb/ListModel.cpp](../../launcher/ui/pages/modplatform/import_ftb/ListModel.cpp#L88) | +43/−38 | 同 11 | 保留 | 上游换 QDirListing、ranges 去重及 Result 解析，错误可记录。本地使用 QDirIterator，`modplatform/import_ftb/PackHelpers.h:51` 返回 Modpack，用空路径跳过。若迁移需同步解析协议并测隐藏目录、重复路径及损坏配置。 |
| [launcher/ui/pages/modplatform/import_ftb/ListModel.h](../../launcher/ui/pages/modplatform/import_ftb/ListModel.h#L68) | +11/−11 | 同 11 | 保留 | 上游重命名路径、改搜索与路径参数为 const 引用、收窄排序枚举并补 override。当前 .cpp 仍按值、旧字段名，不能仅替换头；扫描语义见上一行。 |
| [launcher/ui/pages/modplatform/legacy_ftb/ListModel.h](../../launcher/ui/pages/modplatform/legacy_ftb/ListModel.h#L50) | +1/−2 | 同 11 | 保留 | 上游删翻译函数声明并改空指针写法。当前 legacy_ftb/ListModel.cpp:131 仍定义该成员，单删声明会造成定义不匹配。 |
| [launcher/ui/pages/modplatform/legacy_ftb/Page.cpp](../../launcher/ui/pages/modplatform/legacy_ftb/Page.cpp#L154) | +0/−7 | 本地差异 | 联动 | 上游移除版本弹窗限高及用户取消提示。当前 111、154、212–214 仍限高、连接 aborted 并展示信息框；`Task.h:157` 仍提供信号。是否静默取消应与其他目录页统一。 |
| [launcher/ui/pages/modplatform/legacy_ftb/Page.h](../../launcher/ui/pages/modplatform/legacy_ftb/Page.h#L85) | +0/−1 | 同 11 | 保留 | 上游删除取消回调声明；本地仍有连接和定义，若改为静默取消须成对删除，不能只移植头。 |
| [launcher/ui/pages/modplatform/technic/TechnicPage.h](../../launcher/ui/pages/modplatform/technic/TechnicPage.h#L71) | +10/−12 | 同 11 | 保留 | 上游删事件过滤器，版本槽改 const 引用。本地 TechnicPage.cpp:85、346 仍定义过滤器及按值槽；保留键盘处理与声明的一致性。 |

## Classic 内联编辑器

| 工作区文件与定位 | 上游 +/− | 当前 | 判断 | 对照与处理依据 |
|---|---:|---|---|---|
| [launcher/ui/widgets/EditableLabel.cpp](../../launcher/ui/widgets/EditableLabel.cpp#L51) | +118/−0 | 本地新增 | 改判 | 上游新增 QTextEdit 标签。工作区已有适配版，按文档尺寸调高，Enter/失焦提交、Esc 还原；有修改时外部改名标记冲突，提交时恢复最新值而非覆盖。CSV 旧按钮结论已失效。 |
| [launcher/ui/widgets/EditableLabel.h](../../launcher/ui/widgets/EditableLabel.h#L33) | +46/−0 | 本地新增 | 改判 | 已新增，不是未采用。相对上游单参数信号，本地发送 before/after，增加 cancelEditing 与 editConflict；MainWindow::commitInstanceName 复查实例、锁和旧名。未验证构建注册或交互。 |

## C++ 测试

| 工作区文件与定位 | 上游 +/− | 当前 | 判断 | 对照与处理依据 |
|---|---:|---|---|---|
| [tests/INIFile_test.cpp](../../tests/INIFile_test.cpp#L12) | +28/−1 | 本地差异 | 保留 | 上游将 toList/fromList 放入测试。当前复用公共头并保留 Luna 设置别名用例；重复定义会和现有模板冲突。 |
| [tests/Packwiz_test.cpp](../../tests/Packwiz_test.cpp#L49) | +7/−7 | 同 11 | 保留 | 上游断言换用 SideType、hashFormat、modId 及新字段名。当前 ModIndex.h:73、packwiz/Packwiz.h:49、67–68 仍是 Side、hash_format、mod_id；测试匹配现行接口，未运行。 |

## 实施边界与后续验证

- **IPC**：`Application::messageReceived` 仍不检查 Result，启动期仍可能把原始消息排队，未知消息仍走原日志。若要在入口完全丢弃无效消息并避免记录原文，需另行授权修改 Application.cpp。建议用同一消息对象先解析合法 launch，再解析损坏 JSON、数组、错误参数类型，检查 command 和 args 均为空。
- **复制**：[FileSystem.cpp](../../launcher/FileSystem.cpp) 保持异步接口，增加工作线程内的等待包装；监听失败同步返回，不再跨栈引用结果，按实际请求字节数写帧，响应分段时按事务重读，线程结束才通知。应验证拒绝 UAC、分段回包、部分链接失败、取消及不可读清单。没有替换外部 helper 或新增强制超时，helper 本身卡住仍可能等待。Luna 未见上游 `regenerateUuid()` 契约，未引入新持久化身份字段；未改变 NullInstance 的游戏目录定义。
- **其余**：验证缓存未注册、方法调用失败与跨线程命中；后台刷新排队期间登录、手动刷新、移除账号与取消；缺失可执行文件、VisualVM 快速退出及再次启动。当前不声称这些场景已实测。
