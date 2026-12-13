# Prism 12 复核：F / B / L / R

基线 `11.0.2`（`9a9e8573a`）→ `9119acc19`，现状取 `luna12-integration` 工作树（含并行未提交改动）。从 `build-meson-webui-release/prism12-review.csv` 按**用例首字符**筛选，保留原顺序和复合用例。62 个唯一路径，59 个有上游净差异，3 个两端相同。增删行只计两个上游端点，不表示 Luna 移植量。

## 优先处理

1. **启动内存与元数据刷新（追加授权已补）**：已接入 70% 阈值、读数 0 放行、macOS 压力提示与日志，以及在线 `forceReload`。具体入口与兼容边界见下方。未做运行验证。
2. **快捷方式**：仍走实例 ID 而非上游 UUID。需先确认实例持久标识和 CLI 解析支持，不能只换调用名。复查期间并行改动已接上 Mod 搜索的披露类型参数，不再列为缺失。
3. **错误传播**：导出任务已改 Result，但 ArchiveWriter、MMCZip、解压任务、Meta 和版本文件解析链仍有旧接口。bool 无法携带底层原因；现有异常捕获并不等于没有错误处理。需按声明、定义、调用方一组迁移。
4. **避免误判**：原版实例保存已在共享下载入口完成；资源模型的安装列表由 `ResourcePage.cpp` 调用 `m_model->setResourceList(m_parentDialog->getBaseModel())`，`ResourceModel::getInstalledPackVersion` 按 provider 和 project_id 匹配。不能因构造签名不同就判定完全缺失。

## 追加授权：清单外依赖与行为

- `launcher/HardwareInfo.cpp`：macOS 读取 `kern.memorystatus_vm_pressure_level`，失败或未知值按 Normal 放行；保留 Mach 可用内存供 Luna API 使用。GPU 日志不再建立图形上下文：Windows 动态加载系统 DXGI 按高性能偏好枚举，不写入系统偏好；macOS 读取 `system_profiler` JSON；Linux 解析 `lspci -k` 的 VGA、3D、Display 及驱动信息。BSD 物理字节换算 MiB。外部探测限时 5 秒。
- `launcher/ui/widgets/VersionSelectWidget.{h,cpp}`：`loadList(bool)` 传至列表，初始化时转发 forceLoad；显式刷新入口为 `ui/dialogs/{InstallLoaderDialog,VersionSelectDialog}.cpp`、`ui/java/InstallJavaDialog.cpp`、`ui/pages/modplatform/CustomPage.cpp`（仅游戏和加载器刷新按钮，不改资源搜索）。
- `launcher/meta/VersionList.{h,cpp}`：普通源按索引→列表依次传参；已注册 provider 仍优先。Cleanroom/Outlands 的在线任务读缓存后仍请求 Maven，特殊加载器仍使用自己的 Minecraft 版本筛选。`launcher/ui/java/VersionList.{h,cpp}` 转发至 Java 版本实体；`launcher/java/JavaInstallList.{h,cpp}`、`launcher/ui/widgets/SpecialLoaderVersionList.{h,cpp}` 同步签名，保留原有扫描/重查路径。
- `launcher/meta/BaseEntity.cpp`：在线强刷跳过远端已加载短路，置 stale 并清空 ETag、Last-Modified，避免客户端条件请求；仍复用正在运行的任务。保留 MetaURLOverride、LocalYggdrasil 及源站回退、ForceQt、校验和解析。完成前先更新实体状态。强刷不承诺绕过代理或服务端缓存。
- `launcher/api/LauncherApiCatalog.cpp`：`component.catalog`、`component.versions`、`java.versions` 增加可选 `forceReload`（默认 false）。`offline` 优先，缺文件仍报错，不发网络请求；普通组件先加载索引再取列表，注册源保留原分派。未改变 UUID 或资源搜索。

## 逐文件对照

初审排除 World、meta、启动步骤、资源页面；后续授权仅补硬件/启动内存和 forceReload 所需依赖。表中“编辑”含追加授权，“只读”表示未由本轮修改。仅源码和差异检查，未编译、运行或提交。

| 用例 | 文件 | 上游增删 | 上游具体变化 | 当前判断 | 现状与证据 |
|---|---|---:|---|---|---|
| L04 | `launcher/BaseVersionList.h` | +2/−2 | `getLoadTask(bool forceReload=false)`、`isLoaded() const`。 | 已修复 · 编辑 | 同步带默认值的强刷参数与 const 查询，Meta、Java 元数据、本机 Java 和特殊加载器四个派生列表均已更新。 |
| L04 | `launcher/HardwareInfo.h` | +13/−0 | 增加 macOS Normal/Warning/Critical 内存压力及名称查询。 | 已修复 · 编辑 | 补齐 macOS 分级及名称声明与实现，保留 Windows GpuLaunchPreference。 |
| L02 | `launcher/LaunchController.h` | +5/−5 | 实例指针从 BaseInstance 收窄到 MinecraftInstance，askOfflineName 去 const。 | 保留 · 未改 | 继续接受 BaseInstance，与 Luna 启动实现一致；保留无头、强制本地 Yggdrasil、重认证、取消及游戏进程信号。 |
| F02 | `launcher/MMCZip.h` | +10/−8 | 改包与单文件解压改 Result<>，目录及子目录改 Result<QStringList>。 | 未迁 · 未改 | MMCZip.cpp 仍返回 bool/optional；改包额外支持 onFile 回调。底层失败原因没有通过此接口返回，不能只改头文件。 |
| F01 T01 L01 | `launcher/archive/ArchiveWriter.h` | +7/−5 | open、close 及三种 addFile 均返回 Result<>。 | 未迁 · 未改 | 工作树已用 Handle 管理 archive，但五个接口和实现仍为 bool。资源释放不等于错误传播；实现不在清单。 |
| F01 T01 L01 | `launcher/archive/ExportToZipTask.cpp` | +18/−16 | 导出用 Result、按打开/写入/关闭拼接底层原因，finish 按失败删除输出。 | 部分修复 · 编辑 | 已转换任务、取消分支及 finish；保留排除项、额外文件、符号链接。ArchiveWriter 仍为 bool，现只能提供步骤/文件级错误，不能附加底层原因。 |
| F01 T01 L01 | `launcher/archive/ExportToZipTask.h` | +4/−5 | 删除 optional 错误别名，导出函数、future、watcher 改 Result<>。 | 已修复 · 编辑 | 与新任务实现同步，成功为空 Result，失败取 error()，不再反用 has_value。 |
| F01 T01 L01 | `launcher/archive/ExtractZipTask.h` | +5/−5 | 解压工作函数和异步结果改 Result<>。 | 未迁 · 未改 | ExtractZipTask.cpp 仍按 optional 有值表示错误；已有部分 scan.error() 诊断，保留口令、析构和原子取消。不能单改头文件翻转语义。 |
| F01 T01 L01 | `launcher/filelink/FileLink.h` | +0/−2 | 删除未使用的 m_startTime。 | 已修复 · 编辑 | 已去字段及本头不再需要的 QDateTime 包含；FileLink.cpp 无该成员引用。 |
| F01 T01 L01 | `launcher/icons/IconList.h` | +1/−3 | 递归 addPathRecursively 改 addPath，删除排序和设置变化槽。 | 保留 · 未改 | IconList.cpp 仍调用排序、递归监听并定义 SettingChanged；Luna 还监听安装目录 m_install_dir，不删除配套声明。 |
| F01 T01 L01 | `launcher/icons/IconUtils.cpp` | +10/−15 | 改 QDirListing FilesOnly + ResolveSymlinks，清理未用变量，后缀按 const 引用。 | 已修复 · 编辑 | Qt 6.8 起走新枚举，较旧 Qt 保留 QDirIterator；继续匹配完整文件名或去扩展名，扩展名集合不变。 |
| F01 T01 L01 | `launcher/icons/IconUtils.h` | +1/−1 | isIconSuffix 改 const QString&。 | 已修复 · 编辑 | 与 IconUtils.cpp 参数一致。 |
| B01 | `launcher/include/qtcore.pch.hpp` | +1/−1 | 预编译头的 QDirIterator 换成 QDirListing。 | 适配 · 编辑 | 按 Qt 6.8 条件增加 QDirListing，兼容 CMake 仍允许的 Qt 6.4，保留旧迭代器供其余文件使用。 |
| F01 L01 | `launcher/meta/BaseEntity.h` | +15/−11 | 虚拟 isLoaded、Result parse、loadTask 和 BaseEntityLoadTask 传递 forceReload，收紧状态枚举和访问范围。 | 部分修复 · 编辑 | 已虚拟化 isLoaded，loadTask 和 BaseEntityLoadTask 均接收 forceReload；保留 sourceUrl、状态 setter 和子任务枚举。解析仍是 void/异常，未扩展为整套 Result 迁移。 |
| F01 L01 | `launcher/meta/Index.cpp` | +16/−14 | Index::parse 返回 parseIndex 结果，角色 switch 显式分支，UID 合并使用 find/insert。 | 未迁 · 只读 | 仍是 void 及旧容器访问；保留按 UID 将列表和版本交给 MetadataProvider 的路径（如 Cleanroom）。 |
| F01 L01 | `launcher/meta/Index.h` | +4/−2 | Roles 指定 uint16_t，parse 改 Result override。 | 未迁 · 只读 | 仍匿名枚举、void override，匹配现有 BaseEntity；不是独立的加载失败修复。 |
| F01 L01 | `launcher/meta/JsonFormat.h` | +7/−14 | 以 Result 代替 ParseException；格式版本由枚举改 int，索引、版本、列表和 requires 都返回错误。 | 未迁 · 只读 | 保留旧异常、MetadataVersion、currentFormatVersion 和 void 解析；需同 JsonFormat.cpp 和调用方一起迁移。 |
| F01 L01 | `launcher/meta/Version.cpp` | +4/−3 | Version::parse 返回 parseVersion 的结果，条件块加花括号。 | 未迁 · 只读 | 仍直接调用 void parseVersion，失败走异常，不可单改实现。 |
| F01 L01 | `launcher/meta/Version.h` | +3/−2 | isLoaded 明确 override，parse 返回 Result。 | 部分修复 · 编辑 | isLoaded 已 override，经基类查询亦检查 m_data；解析仍按当前 void 契约。 |
| L04 | `launcher/minecraft/LaunchProfile.cpp` | 0/0 | 两个端点无文件差异。 | 无增量 · 未改 | Luna 新增 runtime-defaults.json、加载器版本范围及库坐标匹配、显式运行时优先与 Java 回退；不是漏合并。 |
| L04 | `launcher/minecraft/LaunchProfile.h` | 0/0 | 两个端点无文件差异。 | 无增量 · 未改 | Luna 声明 applyLoaderJavaDefaults 和 defaultJavaForMinecraft，与实现配套。 |
| L07 F01 B01 | `launcher/minecraft/MinecraftInstance.h` | +7/−9 | 减少头依赖、前置声明，移除 typeName、modsCacheLocation、versionsPath。 | 保留 · 未改 | 仍保留这三个接口及 Luna 的 clientArtifactRoute、运行环境扩展；与实现和 BaseInstance 约定配套，非独立行为遗漏。 |
| F01 | `launcher/minecraft/MojangVersionFormat.cpp` | +64/−63 | 下载、资产索引、分类器、库和版本属性改 Result 链；缺 name 的诊断补空格。 | 部分修复 · 编辑 | 已补诊断空格。仍为异常式校验，保留 javaVersion.majorVersion/component 回退；OneSix 等调用者仍用旧返回值，未宣称已迁移 Result。 |
| F01 | `launcher/minecraft/MojangVersionFormat.h` | +5/−3 | readVersionProperties、versionFileFromJson、libraryFromJson 返回 Result。 | 未迁 · 未改 | 仍是 void、VersionFilePtr、LibraryPtr，和 cpp 一致；调用方需联动。 |
| F01 | `launcher/minecraft/OneSixVersionFormat.h` | +10/−8 | 版本、库、plusJarMod、jarMod、mod 五个入口改 Result。 | 未迁 · 未改 | OneSixVersionFormat.cpp 不在清单，保留现有指针返回和异常契约，避免仅改声明。 |
| F01 | `launcher/minecraft/ProfileUtils.cpp` | +13/−53 | 删除旧 order 文件解析；guardedParseJson 用 Result 转成带错误的 VersionFile。 | 部分修复 · 编辑 | 已移除无调用的旧解析函数和版本常量。OneSix 仍抛异常，沿用 catch 后 createErrorVersionFile，错误占位行为保留。 |
| F01 | `launcher/minecraft/ProfileUtils.h` | +0/−6 | 删除读写覆盖顺序两个入口声明。 | 已修复 · 编辑 | 已移除；仓库 C++ 源未发现调用。保留 PatchOrder 类型别名及版本 JSON 接口。 |
| F01 | `launcher/minecraft/ShortcutUtils.cpp` | +1/−1 | 快捷方式 --launch 参数从 id() 改 uuid()。 | 未迁 · 未改 | BaseInstance 无 uuid()；id() 优先 m_storeInstanceId，否则实例目录名。保留 CLI 可识别值；目录名回退不保证改名后仍有效。 |
| F01 | `launcher/minecraft/VanillaInstanceCreationTask.cpp` | +19/−18 | executeTask 持有实例，设置组件和名称，saveNow 后下载。 | 等效 · 未改 | Luna 的 createInstance 交给 InstanceCreationTask，后者调用 InstanceTask::downloadFiles，入口先执行 m_createdInstance->saveNow()，MinecraftInstance 再保存组件；禁用下载亦覆盖，无需重复写入。 |
| F01 | `launcher/minecraft/VanillaInstanceCreationTask.h` | +12/−9 | 改继承 InstanceTask、持有 unique_ptr<MinecraftInstance>，用 executeTask。 | 等效 · 未改 | 保留 InstanceCreationTask 和 unique_ptr<BaseInstance> 工厂，所有权在父任务，适配 Luna 暂存和取消路径。 |
| F01 | `launcher/minecraft/WorldList.h` | +41/−23 | 新增列与角色、qsizetype、安装/复制/删除任务工厂、removeWorldFromModel 和 override。 | 部分 · 只读 | 工作树已有三种工厂、refreshAsync、快照和写锁；仍用旧索引类型，未见同名 removeWorldFromModel 及完整新角色。没有把并行修改记为本次修复。 |
| F01 | `launcher/minecraft/launch/EnsureAvailableMemory.cpp` | +61/−10 | macOS 按压力分级；其他平台可用内存为 0 放行，阈值由最大分配的 90% 调至 70%，提示总内存。 | 已修复 · 编辑 | 非 macOS 读数 0 放行，低于 max(MinMemAlloc, MaxMemAlloc) 的 70% 才警告；macOS 按压力等级。两条路径共享 LowMemWarning、无头确认及拒绝时失败。 |
| F01 | `launcher/minecraft/launch/EnsureOfflineLibraries.cpp` | 0/0 | 两个端点无文件差异。 | 无增量 · 只读 | Luna 增加客户端校验、ForgeWrapper 库准备、外部原版 classpath 路由；不是此次上游变更。 |
| F01 | `launcher/minecraft/launch/ModMinecraftJar.cpp` | +2/−2 | createModdedJar 失败时带 result.error()。 | 未迁 · 只读 | 仍按 bool 处理，无法给出底层原因；保留 BaseInstance 向 MinecraftInstance 转换，需与 MMCZip 一起改。 |
| F01 | `launcher/minecraft/launch/PrintInstanceInfo.cpp` | +5/−0 | macOS 输出内存压力名称，其他平台保留常规内存信息。 | 已修复 · 编辑 | macOS 启动日志按 Green/Yellow/Red 标示内存压力，保留其他平台原有日志以及 GPU 列表。 |
| F01 L06 | `launcher/settings/INIFile.h` | +5/−5 | 两个 loadFile、saveFile、get、set 的路径、数据或键改 const 引用。 | 保留 · 未改 | INIFile.cpp 仍按值，非功能差异；头文件单改会导致定义不匹配。 |
| F01 L06 | `launcher/settings/Setting.cpp` | +16/−8 | 拆出 retrieve，按原始存储值去重 SettingChanged。 | 已修复 · 编辑 | 已按上游区分未存储与默认值：首次显式设置默认值仍可写入，已有相同值不再重复通知，reset 不变。 |
| F01 L06 | `launcher/settings/Setting.h` | +2/−0 | 新增 protected retrieve() const。 | 已修复 · 编辑 | 声明与实现同步；存储对象采用 QPointer，未绑定或被销毁时不解引用失效对象。 |
| F01 L06 | `launcher/translations/TranslationsModel.h` | +21/−21 | 构造和键参数改 const 引用、多个查询及槽加 const，析构 override，调整 columnCount 和禁拷贝声明。 | 保留 · 未改 | 对应 cpp 不在清单，仍按值和旧限定符；未发现该头差异本身增加翻译能力。 |
| F01 L06 B01 | `launcher/ui/pages/instance/VersionPage.h` | +0/−5 | 去 openedImpl、closedImpl 和 m_wide_bar_setting。 | 保留 · 未改 | VersionPage.cpp 仍以它们恢复、保存工具栏可见性；保留 Luna VanillaInstance 和只读模式。 |
| F01 L06 B01 | `launcher/ui/pages/instance/VersionPage.ui` | +16/−9 | packageView 从 ModListView 改 QTreeView，显式交替色、像素滚动、隐藏根装饰、末列不自动拉伸。 | 等效 · 未改 | 当前 ModListView 构造和 setModel 已设四项，UI 另禁排序；仍带自定义拖放和列宽逻辑，不等于已替换控件。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/DataPackModel.cpp` | +14/−12 | 数据包改传 ResourceFolderModel、const API，使用指定初始化和公共详情请求。 | 适配 · 只读 | 仍构造自 BaseInstance、自己生成详情参数；DataPack loader 和搜索去重保留，资源列表改由 ResourcePage.cpp注入（见下方）。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/DataPackModel.h` | +1/−9 | 删除实例成员与详情 override，构造接资源列表。 | 适配 · 只读 | 仍持有 m_base_instance 并实现 createInfoArguments，当前 ResourceModel 要求该纯虚函数。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/ModModel.cpp` | +60/−54 | Mod 查询增加 excludeDisclosureTypes，统一资源列表与已装版本逻辑，调整版本、端侧及发布过滤。 | 适配 · 只读 | 保留 side、loader、release、MC 版本过滤和 McMod 中文搜索/标题；复查时并行改动已将 m_filter->excludeDisclosureTypes 传入 SearchArgs，ModrinthAPI.h 读取该字段。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/ModModel.h` | +11/−12 | 构造增加 ResourceFolderModel 和 const API，移除部分已装/详情 override。 | 适配 · 只读 | 保留 api_owned、data()、已装状态及详情 override，兼容 Luna 的 API 所有权和本地化标题。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/OptionalModDialog.cpp` | +1/−1 | itemActivated 连接以 ui->list 为接收上下文。 | 缺失 · 只读 | 仍是无 context 的 lambda；sender 就是列表且捕获为空，属连接规范差异，不据此断言存在悬空访问。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/ResourcePackModel.cpp` | +7/−13 | 资源包构造传资源列表和 const API，复用详情请求并统一搜索状态字段。 | 适配 · 只读 | 仍为旧构造和独立 createInfoArguments；基类可通过 setResourceList 获取安装目录，分页及空串判断保留。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/ResourcePackModel.h` | +1/−7 | 构造参数替换，移除实例成员、详情声明。 | 适配 · 只读 | 仍持有 BaseInstance 和可变 API，保留纯虚契约所需 override。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/ShaderPackModel.cpp` | +7/−13 | 光影包改资源列表注入、公共详情请求及新版搜索字段。 | 适配 · 只读 | 仍在子类构造详情请求，安装列表通过基类 setter 注入；搜索排序去重仍在。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/ShaderPackModel.h` | +1/−9 | 光影模型删除实例成员和详情 override，构造接资源列表与 const API。 | 适配 · 只读 | 仍保存 m_base_instance，保持旧 ResourceModel 接口。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/TexturePackModel.cpp` | +2/−2 | 纹理包构造从 BaseInstance 和可变 API 改资源列表及 const API。 | 适配 · 只读 | 仍用旧构造；工作树 texturePackVersions() 在搜索和直接版本查询中共用 1.6 上限，未加载时允许回退。 |
| F01 T01 L01 | `launcher/ui/pages/modplatform/TexturePackModel.h` | +1/−1 | 声明与资源包构造参数同步。 | 适配 · 只读 | 当前与 Luna 父类一致；新增版本筛选辅助及列表、任务成员，不是本次修改。 |
| F01 T01 L01 | `launcher/ui/setupwizard/BaseWizardPage.h` | +1/−1 | BaseWizardPage 父控件默认值 Q_NULLPTR 改 nullptr。 | 已修复 · 编辑 | 已同步，仅语法清理。 |
| F01 T01 L01 | `launcher/ui/setupwizard/JavaWizardPage.h` | +1/−1 | JavaWizardPage 父控件默认值改 nullptr。 | 已修复 · 编辑 | 已同步，Java 选择逻辑不变。 |
| F01 T01 L01 | `launcher/ui/setupwizard/LanguageWizardPage.h` | +1/−1 | LanguageWizardPage 父控件默认值改 nullptr。 | 已修复 · 编辑 | 已同步，不改变语言选择。 |
| F01 L06 | `launcher/ui/themes/CustomTheme.cpp` | +104/−106 | 主题 JSON 读取返回 Result，校验根与必需字段，记录读取失败，QSS 按结果处理。 | 已修复 · 编辑 | 用本地 FS::read 异常边界和 Json::requireObject/requireIsType，先校验颜色对象再写状态；保留绝对路径、基础主题与 QSS 回退。QSS 继续使用本地异常接口。 |
| F01 L06 | `launcher/ui/themes/CustomTheme.h` | +2/−1 | read 从 bool 改 Result<>。 | 已修复 · 编辑 | 已同步，保留 directory()、绝对目录和 fade 默认值。 |
| F01 L06 | `launcher/ui/themes/HintOverrideProxyStyle.cpp` | +6/−1 | 禁用 SH_ComboBox_Popup，避免弹出样式忽略 maxVisibleItems。 | 已修复 · 编辑 | 已返回 0，既有单击和滑块策略不变。 |
| F01 L06 | `launcher/ui/themes/ThemeManager.h` | +6/−6 | Mac 颜色及主题查询改 const 引用，内置图标静态化并移除 OSX、iOS。 | 适配 · 编辑 | 已同步两项 Mac 颜色声明；getCatPack/getTheme 仍与 cpp 按值匹配。保留 AppearanceService 及仍有 qrc 的 OSX、iOS 项。 |
| F01 L06 | `launcher/ui/themes/ThemeManager.mm` | +7/−11 | 仅修改带 NSWindowStyleMaskTitled 的窗口，颜色改 const 引用，删除按亮度切换外观。 | 已修复 · 编辑 | 已在保存原始外观前跳过空窗口和无标题面板，观察块按值保存颜色；保留 Luna 明暗外观切换、关联对象备份与恢复逻辑。 |
| R01 B02 | `launcher/updater/PrismExternalUpdater.cpp` | +77/−80 | 手动检查绕过跳过记录，自动检查静默跳过，非 Skip 清记录，进度立即显示并取消，修正 beta 写入。 | 已修复 · 编辑 | 已传递触发来源，按 skip/tag 写入或删除并同步，空 tag 不处理；allow_beta 原已正确。保留 Luna 配置文件、Flatpak、事件循环超时、防重入、后台任务保护、AppImage 与重启参数。 |
| R01 B02 | `launcher/updater/PrismExternalUpdater.h` | +8/−10 | offerUpdate 增加 triggeredByUser，检查、定时、提示及执行方法加 const。 | 已修复 · 编辑 | 声明和定义同步；保留 ExternalUpdater 无参 override 和 Luna 调度入口。 |
