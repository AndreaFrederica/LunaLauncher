# Classic UI 复核：U01、U02、U05、U04

基线 `luna12-integration` / `41c04d04b`，对照 `9119acc19` 与本批改动。取 `build-meson-webui-release/prism12-review.csv` 用例列**任意位置**的目标编号，排除 `UntrustedModsDialog` 三行，路径去重后 30 行。保留 CSV 的全部相关编号，不将“融合”视作功能等价。以下为源码决策和待测点，并非运行结果。并行负责的文件按基线记录，不覆盖他人改动。

## 世界、对话框与实例视图（13）

| 用例 | 路径 | 差异、处理与待测点 |
|---|---|---|
| U04 | `launcher/minecraft/World.h` | Luna 有 `replace`，缺上游 `containerOffsetPath()`、`loadMetadata()` 和加载标志，构造及枚举也有差异。保留现有声明；延迟读取需连同 World.cpp 和消费者迁移，不能只补头文件。测嵌套存档偏移、损坏 level.dat 和替换。 |
| U01 U02 U05 | `launcher/ui/dialogs/AboutDialog.cpp` | 保留 Luna/Prism 署名、主题致谢、短提交号和未知平台回退；非上游原版版本串。测空提交号及长平台名布局。 |
| U01 U02 U05 | `launcher/ui/dialogs/BlockedModsDialog.cpp` | 保留内嵌/外部浏览器、无头失败、进度、监视目录与浏览器回退。不能按上游简化下载流程；测重试、取消和缺失文件核验。 |
| U01 U02 U05 | `launcher/ui/dialogs/CreateShortcutDialog.h` | Luna 接收 `BaseInstance*` 而非 `MinecraftInstance*`；保留通用入口，测不同实例快捷方式。 |
| U01 U02 U05 | `launcher/ui/dialogs/ExportToModListDialog.h` | 析构 override、参数和模板状态成员命名差异；保留与本地实现配套声明，测模板变更后重导出。 |
| U01 U02 U05 | `launcher/ui/dialogs/IconPickerDialog.h` | 缺 `IconPickerCategory` 和分类槽；并非等价。留给图标模型及对话框联改，测自定义/旧版分类。 |
| U01 U02 U05 | `launcher/ui/dialogs/IconPickerDialog.ui` | 缺 `contextCombo` 与分类可访问名，搜索布局也不同；不单加无接线控件。测分类叠加搜索及高 DPI。 |
| U01 U02 U05 | `launcher/ui/dialogs/MSALoginDialog.h` | 两种认证失败共用 `onTaskFailed`，上游拆为两个槽；本批不改认证。分别测浏览器失败、设备码失败、取消及重试。 |
| U01 U02 U05 | `launcher/ui/dialogs/ReviewMessageBox.cpp` | Luna 顶层逐资源遍历，上游在 Resources 根节点下遍历并联动折叠。保留成对实现，根节点联动未移植；测取消勾选与依赖。 |
| U01 U02 U05 | `launcher/ui/dialogs/ReviewMessageBox.ui` | 缺三态 Resources 根项；单改 UI 会改变读取层级。与 cpp 一并留待迁移，测全选/部分选中。 |
| U01 U02 U05 | `launcher/ui/instanceview/InstanceProxyModel.cpp` | 缺 Playtime 降序及同值自然名次序。未改，需连同设置入口复核，测同名与零时长。 |
| U01 U02 U05 | `launcher/ui/instanceview/InstanceView.h` | 保留 `ProgressValueRole` / `ProgressMaximumRole`，避免破坏 Luna 进度角色；测多实例同时下载。 |
| U01 U02 U05 | `launcher/ui/instanceview/VisualGroup.cpp` | 缺分组图标读取、绘制及偏移；未补，需联查分组元数据。测无图标、窄宽、高 DPI 和折叠命中。 |

## 平台页面（17）

| 用例 | 路径 | 差异、处理与待测点 |
|---|---|---|
| P01 P03 U01 | `launcher/ui/pages/modplatform/DataPackPage.cpp` | 已将误用的 resourcepack / texture-packs 改为 Modrinth `datapack`、CurseForge `minecraft/data-packs`；保留旧 projects 地址。测正例和拒绝资源包路径。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/DataPackPage.h` | 保留类型化对话框工厂、三组模型信号和无筛选语义，URL 由 cpp 提供；测切页重置。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/ResourcePackPage.cpp` | 现有重置、排序、搜索任务进度与两平台 URL 可供纹理包复用；不删除资源包自己的 URL。测排序和换词。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/ResourcePackPage.h` | 保留无筛选、虚拟 URL 与受保护搜索槽，供纹理包继承，不强换上游描述符。测资源包帮助入口。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/TexturePackPage.cpp` | 上游新增，Luna 两份清单均未列该编译单元。**不新增孤立 cpp**：公共初始化落在同名头的工厂，搜索、URL 和进度复用 ResourcePackPage.cpp，索引开关走 ResourcePage。测双平台搜索及重装。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/TexturePackPage.h` | 工厂统一绑定模型、排序、详情缓存、版本/项目/重置、当前行与下载按钮；保留纹理包单复数和专用模型。测一次点击只生成一个任务。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlameModel.h` | 保留共享指针列表回调及本地错误签名，非上游值容器；测分页失败与重试。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlamePage.cpp` | 基线按键防抖、同步详情不同于上游 textEdited 与按项目验旧的详情任务。交并行负责人，不在本批改动；测粘贴、A→B 迟到、关窗。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlamePage.h` | 基线缺上游独立详情任务；声明与 cpp 由同一负责人处理。本批不改，测任务生命周期。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlameResourceModels.cpp` | 保留按实例 MC 单版本搜索、查文件不传多版本及空下载地址判定；绕过不适用的全量版本准备，保留 TexturePack 类型。测受限下载。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlameResourceModels.h` | 保留 `BaseInstance` 构造与 provider 缓存/调试标识；不套用单例 API 所有权。测缓存隔离。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlameResourcePages.cpp` | 纹理页只选专用模型，去掉五份重复的警告链接解码；共享入口仍校验协议。测双编码链接、跨平台和非法协议。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/flame/FlameResourcePages.h` | 移除五个 URL 重写声明，保留各页工厂、能力判断和平台 ID；测无 CurseForge 能力时的回退。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/modrinth/ModrinthModel.h` | 保留 Luna 指针容器、活动任务、分页及错误签名；排除条件经既有 Filter 在 cpp 透传。测连续切换筛选及分页。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/modrinth/ModrinthPage.h` | 保留成员 API、双任务与回车过滤器；cpp 改 textEdited 防抖、回调验页/项目、缓存版本同格式。测粘贴、清空与旧图标回调。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/modrinth/ModrinthResourcePages.cpp` | 保留平台建模，抽走纹理重复接线；Mod 页显式启用披露排除，分类回调绑定页面。测关窗和重新打开。 |
| P01 P03 U01 | `launcher/ui/pages/modplatform/modrinth/ModrinthResourcePages.h` | 保留 Luna 派生工厂、插件扩展和平台标识；不移植上游整套工厂 ABI。测资源类型及页可见性。 |

## 直接依赖与追加复核

- `ResourcePage.cpp/.h`、`ResourceModel.cpp/.h`：统一解析无协议 `remoteUrl` 后只放行 HTTP(S)，验证目标页，任务回调绑定页面；补版本选择恢复、已选/已安装标签、无效行、取消、后台行排队和过期版本请求保护。保留 Luna 发布类型优先级、MC 百科、下载原因和依赖入口。`ShaderPackPage.cpp` 同步上游 `shader` / `minecraft/shaders`。`TexturePackModel.cpp/.h` 不再嵌套等待或共用全局版本缓存，按元数据完成或 4 秒超时恢复普通搜索，保留 ≤1.6 截止及不可用时回退。
- T01 L01 `launcher/ui/widgets/ModFilterWidget.ui`：移植上游 15 个 Advanced exclusions 控件，包括 AI 五项、广告、闪烁风险、系统交互、遥测四项、衍生、付费、归档。仅 Modrinth Mod/整合包显式启用，不按 extended 猜测 JS 提供方能力。
- T01 L01 `launcher/ui/widgets/ModFilterWidget.h`：保留 `unique_ptr`、Side 与原有加载器接口；排除键进入 Filter 比较，组件持有版本任务。保留默认参数兼容未改调用方。
- T01 L01 `launcher/ui/widgets/ModFilterWidget.cpp`：先准备实例筛选，再异步接版本模型，加载中或不可用时禁用版本控件；不重复启动运行中的任务，finished 绑定组件，回填时阻断信号。重装仅展示加载器和版本。
- `ModModel.cpp`、`modrinth/ModrinthModel.cpp` → `launcher/modplatform/ResourceAPI.h` → `launcher/modplatform/modrinth/ModrinthAPI.h`：追加字段而不移动 Hangar 的 pluginLoaders；固定披露键逐项生成独立 `disclosure_types!=…` 分组，清空后不发该条件。`ModPage.cpp/.h` 在重装时重载所选项目版本，不重建整页。
- **验证边界**：静态核对 CSV、UI XML、映射与源码差异；未构建、运行、联网下载或提交。待测缓存命中/加载失败/关窗、单选/多选/清空、快速切换加载器、跨平台跳转、重装与真实下载。未改构建清单、CSV、UntrustedModsDialog 或并行负责的 FlamePage / FlameModIndex。上游对话框创建时 suppressInitialSearch 需要外层工厂配合，本批不声明已覆盖。
