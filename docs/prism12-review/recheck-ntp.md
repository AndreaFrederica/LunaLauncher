# Prism 12 复核：N / T / P

范围：`luna12-integration` 的 `41c04d04b`，按 `build-meson-webui-release/prism12-review.csv` 的「用例」首字符筛选，N 32、T 20、P 18，共 70 个唯一路径。多用例行只记一次。仅静态审阅，未构建、运行或提交。行号指 Luna 快照；建议中的测试均未执行。

## 后续修复（工作树，未提交）

下表增删数字与未修订项仍对应首次审阅快照；标有「本轮」的结论对应后续工作树。以下只做静态检查，不将建议用例记为通过。

- **F / N**：修正 CurseForge 端侧合并、ATLauncher 未知加载器拒绝。保留原有 Luna 字符串接口、异常捕获和无 loader 的包；不把这一项描述为整条 Result 迁移。另修正 Modrinth 导出回调寿命和 Solder 计数初值。
- **P / Classic**：`FlamePage.cpp/.h` 用单独的 NetJob 请求 `/mods/{id}/description`。不能只换成 `getProjectInfo`：本地 `ResourceAPI.cpp` 会调用 `FlameAPI.h::loadExtraPackInfo` → `FlameMod::loadBody` → `getModDescription` → `lock.exec()`。列表已提供链接、作者和摘要；正文请求失败不清版本，版本请求完成不覆盖正文。
- **关联实现（不另计 CSV 行）**：`launcher/ui/pages/modplatform/flame/FlameModel.cpp` 的 `#ID` 查询改走 `getProject`，检查返回 ID 并复用列表插入，避免单项声明插入两行。搜索换代先失效再取消，不依赖 abort 信号先后；分页防重入。图标未命中缓存时登记回调，完成取走，失败或重搜清理。
- **T**：收紧版本搜索、标签悬停连接寿命；项目描述按实际布局行数限高。没有修改 DataPackPage、ModFilterWidget、OverrideUtils.cpp、InstanceCreationTask.cpp。它们的表内内容如有，仍是原始审阅意见，不代表其他并行工作的当前状态。
- **文件边界**：本轮改 11 个现有源码文件，不新增源文件。`docs/prism12-review/recheck-ntp.md` 为上一轮新增、本轮更新。工作树已有未跟踪 `launcher/modplatform/flame/FlamePackIndex.cpp`、`launcher/modplatform/flame/FlamePackIndex.h`，是既有 `FlameModIndex.cpp` 委托解析所需，不是本轮创建；集成时需一并核对。

待运行：快速换搜、A→B→A、同一行重搜、响应倒序、正文失败或空值、关窗后网络返回、首次空搜索、#ID 单行、图标冷缓存；分别核对选中版本、确认按钮和图标。未做联网、编译或 UI 验证。

**读表**：每行数字分别为 `11.0.2`（`9a9e8573a`）→ `9119acc19` 与同基线 → Luna 的同路径增删行，按 `git diff --no-renames --numstat` 计算。`同基线` 也可能是两端都无该路径；替代实现另列在第三栏。旧异常接口与 Result 不同不等于未校验；Classic 页面结论不外推到 Neo。

## 迁移、桌面与格式

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/DataMigrationTask.cpp`<br>T04<br>+1/−2 · +212/−49 | 复制信号 fileCopied 增加接收者 this、收窄捕获并去掉 QDirIterator 引用 | 等价：Luna 已改异步迁移，235 行 watcher.finished 绑定 this，不再用原复制回调 | 保留；测迁移中关闭窗口 |
| `launcher/DataMigrationTask.h`<br>T04<br>+2/−2 · +28/−16 | 源和目标从 const QString& 改为值成员 | 等价：48 行 m_source/m_target 均持有 QString，不依赖调用参数寿命 | 保留；临时路径字符串启动后再执行 |
| `launcher/DesktopServices.cpp`<br>T05<br>+7/−0 · +9/−1 | Linux/FreeBSD/OpenBSD 增 desktopEnvironment() 读 XDG_CURRENT_DESKTOP | 部分：Application.cpp:1709、ui/MainWindow.cpp:279 直接 qgetenv 判断 gamescope；本文件另有 Windows url.dll 回退 | 统一读取入口时保留 Windows 无 GUI 打开链接回退 |
| `launcher/DesktopServices.h`<br>T05<br>+5/−0 · 同基线 | 增加 QtSystemDetection 和三系统条件声明 | 缺接口但上述直接读取可用，未见缺符号调用 | 与实现同步增加平台保护，不向其他平台暴露 |
| `launcher/StringUtils.h`<br>T05<br>+1/−1 · 同基线 | humanReadableFileSize 去掉第二参 use_si | 差异：StringUtils.cpp:165 仍按 bool、int 接收，移植上游二参精度调用会转成布尔 | 保留 SI 能力；逐调用核查精度，用显式三参 |

## 认证

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/minecraft/auth/Parsers.h`<br>N05 L05<br>+6/−7 · 同基线 | 解析入参改 const QByteArray&；Mojang profile 改 Result，移除 getBool/rollout 声明 | 部分：Parsers.cpp:292 仍 bool，skins/SkinRequests.cpp:144 合并解析失败与无皮肤；438/461 仍定义 rollout 并用 getBool | 需要错误详情时同步实现、消费者与声明；不要单改头或只删 getBool |

## ATLauncher

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/atlauncher/ATLPackIndex.cpp`<br>N01 F01<br>+17/−12 · 同基线 | 包索引和版本子项用 TRY 传递必填字段错误，safeName 仍清洗后加 .png | 旧 Json::require 异常链，非缺少 id/versions 校验 | 用缺 minecraft 的嵌套版本检查调用方拒绝半成品 |
| `launcher/modplatform/atlauncher/ATLPackIndex.h`<br>N01 F01<br>+1/−1 · 同基线 | loadIndexedPack 从 void 改 Result | 声明仍与本地 cpp 一致，调用方不能显式检查返回值 | 与索引消费点一起改，失败不入列表 |
| `launcher/modplatform/atlauncher/ATLPackInstallTask.h`<br>N01 F01<br>+26/−25 · 同基线 | 解压 future/watcher 从 optional 改 Result，持有 unique_ptr 实例；枚举定宽、参数改引用 | 仍 optional、旧 jobPtr/abortable，无该实例成员；不能据此认定泄漏 | 随安装流程核对取消、解压失败和实例移交，再改所有权 |
| `launcher/modplatform/atlauncher/ATLPackManifest.cpp`<br>N01 F01<br>+87/−74 · 同基线 | 加载器先映射枚举，未知类型返回 unexpected；mods、configs、keeps/deletes 逐层 TRY | 本轮已修：规范化 type，只接受 forge/neoforge/fabric，其他抛 JSONValidationError，由 ATLPackInstallTask 捕获；Fabric 读 metadata.loader，其余读 version | 测未知类型、缺 loader、大小写及 latest/recommended/choose |
| `launcher/modplatform/atlauncher/ATLPackManifest.h`<br>N01 F01<br>+5/−2 · 同基线 | VersionLoader.type 由 QString 改 ModLoaderType，loadVersion 接收 const JSON 并返回 Result | 仍字符串，ATLPackInstallTask.cpp:378/399 还比较 fabric | 解析与选择版本分支一起迁移，勿只换成员类型 |
| `launcher/modplatform/atlauncher/ATLShareCode.h`<br>N01 F01<br>+3/−1 · 同基线 | loadShareCodeResponse 改 const 对象和 Result | ATLShareCode.cpp:49 仍 void、可变引用；错误没有返回通道 | 分享码响应解析与调用处一起改；测错误对象 |

## CurseForge 清单、解析与导出

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/flame/FileResolvingTask.cpp`<br>N01 N04 F01<br>+109/−139 · +31/−14 | 三段请求改用新 API、Result 和 pack.resourceType；项目元数据解析异常可降级 | 部分：仍 classId 映射、World→saves、SHA1 回退；项目解析 catch 调 fail。Luna 另拒绝意外/缺失文件 ID 并标记回退来源 | 区分可选项目详情与必需文件清单，保留缺文件硬失败和子进度 |
| `launcher/modplatform/flame/FileResolvingTask.h`<br>N01 N04 F01<br>+2/−2 · +1/−0 | 析构标 override、executeTask 去冗余 virtual | 等价：仍虚析构和 override；Luna 增 getSubTasks 暴露进行中请求 | 保留子任务枚举，不需单做样式迁移 |
| `launcher/modplatform/flame/FlameModIndex.cpp`<br>N01 N04 F01<br>+59/−111 · +8/−7 | side 初始化移到 gameVersions 循环前；项目解析拆出，版本改 Result | 本轮已修：在 gameVersions 循环外初始化一次，混合端合并为 UniversalSide；保留 fileLength、依赖映射及已有项目解析委托 | 测 Client 后接 Forge、反序双端、重复端和无端标签 |
| `launcher/modplatform/flame/FlameModIndex.h`<br>N01 N04 F01<br>+3/−7 · 同基线 | 移除项目、URL、正文旧声明；版本列表及单项返回 Result | 部分：FlameAPI.h:153/169 仍调 loadIndexedPack/loadBody，版本使用旧签名 | 先迁移适配器，不能只删除旧 API；端侧修复无需改头 |
| `launcher/modplatform/flame/FlamePackExportTask.h`<br>N01 N04 F01<br>+0/−2 · +20/−3 | 去掉实例字段 FlameAPI api | 仍持有 api，并扩展 Candidate、knownFiles、modMode 和根目录附加文件 | 切换共享 API 前核实并发任务隔离，保留远端哈希核验 |
| `launcher/modplatform/flame/PackManifest.cpp`<br>N01 N04 F01<br>+27/−26 · +19/−7 | V1 嵌套解析和类型/版本拒绝改 Result，完成标志改 isLoaded | 旧异常实现已有类型/版本检查；Luna 另拒绝非正 ID、重复 fileID、空 MC 版本并定位 files 下标 | 保留更严格校验；测重复 ID 与不支持版本 |
| `launcher/modplatform/flame/PackManifest.h`<br>N01 N04 F01<br>+3/−4 · +4/−0 | 移除 File.resourceType，状态改名并调整 loadManifest 签名 | 仍有独立 resourceType、is_loaded 及 Luna 的 fromModrinthFallback；解析任务直接写旧字段 | 先统一项目类型来源，再清理重复字段，保留回退标记 |

## FTB

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/ftb/FTBPackInstallTask.h`<br>N01 N04 F01<br>+4/−3 · +1/−1 | copyBlockedMods 返回 bool，去旧失败槽与复制表，增加实例所有权 | 不同实现：本地拆出 BlockedMod.h，cpp:396 起按任务失败状态处理 void 复制；438/442 显式失败 | 测目标非法和写失败仅一次终态，不机械替换返回值 |
| `launcher/modplatform/ftb/FTBPackManifest.h`<br>N01 N04 F01<br>+4/−2 · 同基线 | loadModpack/loadVersion 变 const 入参和 Result | 仍 void，FTBPackInstallTask.cpp:174 以异常原因报告清单失败 | 联改两层解析及调用；测无版本和坏文件项 |

## 清单导出与覆盖文件

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/helpers/ExportToModList.cpp`<br>N01 N04 F01<br>+80/−52 · 同基线 | 五种序列化及模板改 const 列表引用、显式位测试，mod_id 改 modId | 仍按值及旧访问器，格式分支存在，未见因该重构少一种格式 | 保留模板兼容，做五格式及自定义模板的空作者/多作者对照 |
| `launcher/modplatform/helpers/ExportToModList.h`<br>N01 N04 F01<br>+6/−4 · 同基线 | Formats 定宽，OptionalDataValue 增 None 并用 Q_DECLARE_FLAGS，列表改 const 引用 | 旧 OptionalData 枚举没有显式 None，组合选项类型不同 | 连同实现迁移，校验零掩码和 Authors+Version |
| `launcher/modplatform/helpers/OverrideUtils.cpp`<br>N01 N04 F01<br>+24/−26 · 同基线 | 覆盖目录改 QDirListing FilesOnly/ResolveSymlinks/Recursive | 仍 QDirIterator 递归加 isFile；两版都按名称 split 截相对路径，非上游新增修复 | 覆盖同名子目录及符号链接；用根目录相对路径并检查越界 |
| `launcher/modplatform/helpers/OverrideUtils.h`<br>N01 N04 F01<br>+2/−2 · 同基线 | createOverrides/readOverrides 仅参数驼峰化 | 等价：QString 引用类型和调用契约不变 | 无需独立迁移 |

## FTB 导入与旧版源

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/import_ftb/PackHelpers.cpp`<br>N01 N04 F01<br>+46/−66 · 同基线 | 目录缺失与字段错误改 Result，loader 走统一映射，旧版 targets 限定四种 | 旧 parseDirectory 缺文件或异常返回空包，按字符串分支；旧版本解析无错误返回 | 区分缺 instance.json、坏字段与无旧 version.json，测 NeoForge/Quilt |
| `launcher/modplatform/import_ftb/PackHelpers.h`<br>N01 N04 F01<br>+2/−2 · 同基线 | parseDirectory 和 legacyInstanceParsing 改 const 路径引用、Result | 仍返回 Modpack/void，无法由返回值区分旧版解析失败 | 与目录扫描方一起改，失败项不要显示为空包 |
| `launcher/modplatform/import_ftb/PackInstallTask.h`<br>N01 N04 F01<br>+8/−3 · 同基线 | 按值接收 Modpack 后 move，任务独占 MinecraftInstance | 仍 const& 拷贝 m_pack，复制 future 为 bool，未引入该实例成员 | 保留包快照；核查复制取消后临时实例释放 |
| `launcher/modplatform/legacy_ftb/PackFetchTask.h`<br>N01 N04 F01<br>+7/−7 · +1/−1 | 构造 explicit、解析静态化、失败原因 const 引用，成员改名 | 部分：Luna 已公开 static parseAndAddPacks，仍旧 jobPtr 和按值失败槽 | 保留静态解析入口，改槽时同步连接 |
| `launcher/modplatform/legacy_ftb/PackInstallTask.h`<br>N01 N04 F01<br>+12/−11 · 同基线 | 安装任务持有实例；解压改 Result 列表，构造 explicit、成员规范化 | 仍 optional 列表与旧 abortable，缺逐项解压错误返回 | 联改解压生产者和 watcher，验证取消不继续安装 |
| `launcher/modplatform/legacy_ftb/PrivatePackManager.cpp`<br>N01 N04 F01<br>+12/−11 · 同基线 | FS 读写由 catch 改检查 Result，成功才清 dirty | 等价核心：47–66 行仍 try/catch，读写成功路径才清 dirty，异常细节被隐藏 | 保留失败可重试，补不可写文件诊断 |

## Modrinth 导出

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/modrinth/ModrinthPackExportTask.cpp`<br>N01 N04 F01<br>+57/−51 · +83/−28 | 使用 MinecraftInstance、新 SideType、Result 解析；成功回调显式绑定 this | 本轮已补：版本查询成功连接绑定 this；保留异常报告、nilmods、lunaui、links 主机及哈希校验 | 测导出中销毁及链接校验 |
| `launcher/modplatform/modrinth/ModrinthPackExportTask.h`<br>N01 N04 F01<br>+3/−5 · +9/−2 | 实例指针收窄到 MinecraftInstance，ResolvedFile 使用 SideType | 仍 const BaseInstance* 和 Side，默认 UniversalSide；另有 localSides、modMode、rootExtraFiles | 先核实非 MC 调用，再收窄；测 bundled/links 两种模式 |

## Technic

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/modplatform/technic/SingleZipPackInstallTask.h`<br>N01 N04 F01<br>+3/−3 · 同基线 | 构造改按值，解压 optional 列表改 Result 列表 | 仍 const 引用入参、optional future/watcher，缺结构化解压原因 | 一起改生产端和完成槽，测空包与坏 ZIP 分开报错 |
| `launcher/modplatform/technic/SolderPackInstallTask.h`<br>N01 N04 F01<br>+4/−4 · 同基线 | m_modCount 默认 0，解压 bool 改 Result，去冗余 virtual | 本轮已补 m_modCount = 0，解压仍 bool，未移植 Result | 测零 mod 和单个解压失败 |
| `launcher/modplatform/technic/SolderPackManifest.cpp`<br>N01 N04 F01<br>+16/−14 · 同基线 | recommended/latest/builds 与构建中 minecraft、mods 的 name/md5/url 用 TRY | 仍 require 异常校验，缺逐层 Result 而非缺字段读取 | 测坏 md5 字段类型和非对象 mod，错误附条目位置 |
| `launcher/modplatform/technic/SolderPackManifest.h`<br>N01 N04 F01<br>+4/−2 · 同基线 | loadPack/loadPackBuild 改 const JSON、Result | 旧 void 和可变引用与本地实现配对 | 同步改两阶段调用，前一阶段失败不再请求构建 |

## 实例创建

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/dialogs/NewInstanceDialog.ui`<br>T04 L06 B01<br>+18/−4 · +14/−0 | 新增 Location 标签、instDirBox、buddy 和 Tab 顺序 | 部分等价：NewInstanceDialog.cpp:116/389 填充并读取 storeBox，280/300 按 importing 隐藏；UI 为 Install to 而非上游焦点布局 | 保留多存储语义，核对键盘焦点和导入时目标选择 |

## Classic 资源通用页

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/pages/modplatform/DataPackPage.cpp`<br>P01 P03 U01<br>+48/−11 · 同基线 | 修复 URL 规则为 Modrinth /datapack/、CF /minecraft/data-packs/，构造时连接通用模型 | 缺失：36–37 行仍为 /resourcepack/ 和 /minecraft/texture-packs/；ResourcePage.cpp:554 实际取该表 | 优先只改两条规则，测两站 slug、尾斜杠、旧 projects 链接及资源包反例 |
| `launcher/ui/pages/modplatform/DataPackPage.h`<br>P01 P03 U01<br>+1/−30 · 同基线 | 模板 create/虚拟描述迁至带 provider、api 的通用构造 | 仍由 create<T> 连版本、项目信息和重置，urlHandlers 仍虚函数 | URL 修复可独立完成；统一构造时防重复连接 |
| `launcher/ui/pages/modplatform/ResourcePackPage.cpp`<br>P01 P03 U01<br>+47/−12 · 同基线 | 资源包 URL 和索引属性转描述符，统一建模接线 | 原 urlHandlers 仍正确使用 resourcepack/texture-packs，搜索和进度在 triggerSearch | 保留这两条规则，不随数据包一起替换 |
| `launcher/ui/pages/modplatform/ResourcePackPage.h`<br>P01 P03 U01<br>+1/−31 · 同基线 | 移除模板工厂，接收 ResourceDownloadDialog、provider、api | 仍用 ResourcePackDownloadDialog 与模板创建，平台子类补齐控件信号 | 迁移时检查版本切换只触发一次 |
| `launcher/ui/pages/modplatform/TexturePackPage.cpp`<br>P01 P03 U01<br>+82/−0 · 同基线 | 新增独立纹理页实现、可选注入模型、清空选择并监听搜索进度 | 无同名 cpp；Luna 经 TexturePackPage.h 继承 ResourcePackPage.cpp，两平台子类接线，非缺整个页面 | 核实纹理模型转换及排序重搜；不要孤立添加源文件 |
| `launcher/ui/pages/modplatform/TexturePackPage.h`<br>P01 P03 U01<br>+11/−29 · 同基线 | 由继承资源包页改直接继承 ResourcePage，声明 triggerSearch 和可选模型 | 仍继承 ResourcePackResourcePage 并以模板绑定 TexturePackResourceModel | 若独立化则一起改基类、实现及两家构造 |

## Classic CurseForge

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/pages/modplatform/flame/FlameModel.h`<br>P01 P03 U01<br>+2/−2 · 同基线 | 搜索完成改 const 值对象列表，失败原因改 const 引用 | 本轮：搜索代次守卫；完成槽收 const 指针列表引用、失败槽收 const QString&，保留 Luna 共享对象契约 | 测连续翻页及前一次搜索晚到 |
| `launcher/ui/pages/modplatform/flame/FlamePage.cpp`<br>P01 P03 U01<br>+89/−76 · 同基线 | textEdited 350ms 防抖，详情异步按 addonId 验旧并保存版本 | 本轮已修：textEdited 350ms，保留回车即时搜索；正文、版本并行，QPointer + 选择代次 + 当前行守卫；清空旧建议、阻止下拉框填充期间误选 | 测 A→B→A、粘贴与关窗，摘要回退不得重复 |
| `launcher/ui/pages/modplatform/flame/FlamePage.h`<br>P01 P03 U01<br>+13/−14 · 同基线 | 删除 eventFilter，增加 m_extraJob，索引与计时器改名 | 本轮已补独立 m_extraJob、选择代次、closedImpl 与取消和显示辅助函数；保留 eventFilter 仅拦截回车 | 离页再进入验证旧回调不更新新页面 |
| `launcher/ui/pages/modplatform/flame/FlameResourceModels.cpp`<br>P01 P03 U01<br>+8/−11 · 同基线 | 纹理模型从资源列表取实例并用共享 API，直接测空下载地址 | 仍由 m_base_instance 取 MC 版本、new FlameAPI、isOptedOut 判空；过滤意图相同 | 改注入前核实 API 所有权，保留禁止分发处理 |
| `launcher/ui/pages/modplatform/flame/FlameResourceModels.h`<br>P01 P03 U01<br>+2/−6 · 同基线 | 直接包含 TexturePackModel.h，构造改 ResourceFolderModel*，去元信息覆写 | 仍依赖 ModModel/FlameResourcePages 及 BaseInstance 构造 | 解除间接 include 时同步工厂和元信息来源 |
| `launcher/ui/pages/modplatform/flame/FlameResourcePages.cpp`<br>P01 P03 U01<br>+21/−193 · 同基线 | 五类子类改工厂，CF 注入专用纹理模型、非扩展 Mod 筛选 | 仍按子类接线，FlameTexturePackPage:121 创建专用模型；旧 openUrl 分流仍在 | 统一工厂时保留专用模型、站点跳转和可见性 |
| `launcher/ui/pages/modplatform/flame/FlameResourcePages.h`<br>P01 P03 U01<br>+8/−136 · 同基线 | 五个 Flame 页面类换五个 create 函数 | 仍声明派生类，调用端依赖其类型和 shouldDisplay | 替换模板调用点后再删类，验证禁用提供方 |

## Classic Modrinth

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/pages/modplatform/modrinth/ModrinthModel.h`<br>P01 P03 U01<br>+14/−20 · 同基线 | 完成回调换值列表，失败新增 networkErrorCode；静态 debugName、去旧分页字段 | 旧失败槽仅 QString，列表用共享指针，页大小字段仍 20 | 保留网络码用于区分限流与普通错误；测末页 |
| `launcher/ui/pages/modplatform/modrinth/ModrinthPage.h`<br>P01 P03 U01<br>+7/−11 · 同基线 | 去页面级 m_api、getCurrent 和事件过滤，调试/缓存名静态化 | 仍持有 ModrinthAPI、暴露 current 并过滤事件，缓存命名仍 ModrinthModpacks | 与 cpp 同步迁移，保留缓存键，测输入法提交 |
| `launcher/ui/pages/modplatform/modrinth/ModrinthResourcePages.cpp`<br>P01 P03 U01<br>+19/−112 · 同基线 | 五类改 prepareModrinth + 共享 API 工厂，Mod 页打开扩展筛选 | 旧派生页分散创建与接线；有对应页面，不代表已接入新排除条件 | 保留扩展筛选开关，联查下方 ModFilterWidget 三项 |
| `launcher/ui/pages/modplatform/modrinth/ModrinthResourcePages.h`<br>P01 P03 U01<br>+6/−123 · 同基线 | 五个 Modrinth 子类改返回通用页面的工厂声明 | 仍声明平台专用类，类型与旧对话框配套 | 统一对话框调用后再收敛，逐类检查筛选可见性 |

## 环境、详情、Java 与语言

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/widgets/EnvironmentVariables.cpp`<br>T01 L01<br>+1/−1 · 同基线 | 保存时对键和值都 trimmed | 差异：直接取两列文本，空白键名不会自动纠正；值首尾空格也被保留 | 先规范键并处理重名，值可能有意含空格，明确策略再改 |
| `launcher/ui/widgets/InfoFrame.cpp`<br>T01 L01<br>+6/−11 · +83/−0 | hover 绑定 label，取消文件夹早退，四类图像显式保持比例 | 本轮已补 hover 接收者 label；保留 FOLDER 清空与现有图像接口 | 另核对目录 mod 和宽图标 |
| `launcher/ui/widgets/JavaWizardWidget.h`<br>T01 L01<br>+22/−14 · 同基线 | 状态枚举定宽、析构 override、javaVersionSelected 改 const 引用并整理成员名 | 旧枚举与按值智能指针仍在，状态集合未少 | 签名与 cpp 成组更新，无需改 Java 判定策略 |
| `launcher/ui/widgets/LanguageSelectionWidget.cpp`<br>T01 L01<br>+46/−43 · 同基线 | 控件移入初始化列表，文案改 Use system regional standards | 仍 Use system locales；同读 UseSystemLocale 并调用 setUseSystemLocale | 行为保留，改文案时同步翻译 |
| `launcher/ui/widgets/LanguageSelectionWidget.h`<br>T01 L01<br>+7/−7 · 同基线 | 构造 explicit、析构 default override、成员加 m_、标未用槽参数 | 旧成员及析构写法，设置变化槽仍存在 | 无需单改，跟随 cpp 统一 |

## Classic 筛选

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/widgets/ModFilterWidget.cpp`<br>T01 L01<br>+236/−157 · 同基线 | 改 finished 异步挂接版本模型，新增披露排除信号和 loader/version-only 模式 | 缺失：198–222 行仍有 4000ms 定时器和局部 loop.exec，无披露控件链 | 取消嵌套等待，处理已运行、失败及窗口销毁；与查询层联动 |
| `launcher/ui/widgets/ModFilterWidget.h`<br>T01 L01<br>+24/−15 · 同基线 | Filter 增 excludeDisclosureTypes 并纳入比较，改 SideType、工厂所有权和 setLoaderVersionOnly | 仍 unique_ptr、旧 Side；无排除字段和相等比较，无法表达该选项 | 先补字段、比较和查询传递，避免只改 UI 或混用 QObject 所有权 |
| `launcher/ui/widgets/ModFilterWidget.ui`<br>T01 L01<br>+118/−4 · 同基线 | 新增 Advanced exclusions：AI 分类、广告、闪烁风险、系统交互、遥测、衍生、付费、归档 | 缺失：Classic 无这组复选框；不能由原 release/side 筛选替代 | 按提供方支持显示，测单选、组合、清空后重新请求 |

## 页面容器、进度与版本选择

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `launcher/ui/widgets/PageContainer.cpp`<br>T01 L01<br>+33/−24 · +110/−2 | 模型改初始化列表、回调 const 引用，索引访问前加 Q_ASSERT | 等价且更强：295–305 行无效索引运行时 showPage(-1) 并返回；另有可见性同步 | 保留运行时守卫，测筛到零项后恢复 |
| `launcher/ui/widgets/PageContainer.h`<br>T01 L01<br>+2/−2 · +5/−0 | 构造 explicit、析构 override default | 旧构造和析构，另声明 synchronizePageVisibility 等 Luna 接口 | 保留可见性同步，不需独立改签名 |
| `launcher/ui/widgets/ProgressWidget.h`<br>T01 L01<br>+0/−3 · 同基线 | 删除阻塞 exec(shared_ptr<Task>) | ProgressWidget.cpp:71–80 仍实现局部事件循环，watch 已可用 | 先迁移阻塞调用再删接口；测取消和关窗 |
| `launcher/ui/widgets/ProjectItem.cpp`<br>T01 L01<br>+9/−8 · +1/−1 | 图标高度从 0 起算并统一边距，描述绘制高度按 num_lines 而非字符数 | 本轮已按 num_lines 限高；保留 Luna 复选框命中修复，未换图标几何 | 测长中文及无图标行 |
| `launcher/ui/widgets/VersionSelectWidget.cpp`<br>T01 L01<br>+3/−3 · 同基线 | 搜索连接加 this；loadList(forceReload) 转发给 getLoadTask | 本轮已补 textEdited 接收者 this。加载仍无参；meta/VersionList.cpp 走在线任务或 provider，不能断言刷新无效 | 强刷仍需核查基类、缓存、运行任务复用及按钮 |
| `launcher/ui/widgets/VersionSelectWidget.h`<br>T01 L01<br>+1/−1 · 同基线 | loadList 增默认 false 的 forceReload | 仅无参，与 BaseVersionList.h:66 配套，无显式区分首次和强刷 | 基类、各实现和刷新按钮一起改，默认调用保持兼容 |

## 桌面注册

| 路径 · 用例 · 上游 / Luna 增删 | 上游变化 | Luna 等价路径或缺口 | 建议 |
|---|---|---|---|
| `program_info/org.prismlauncher.PrismLauncher.desktop.in`<br>P07<br>+1/−1 · +0/−13 | 桌面 MimeType 加 x-scheme-handler/modrinth | 等价：program_info/org.lunalauncher.LunaLauncher.desktop.in 已含该 scheme、mrpack MIME 和 Exec %U | 保留 Luna AppID；安装后另验系统关联，不恢复 Prism 文件 |
