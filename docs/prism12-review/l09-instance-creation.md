# L09 / L10 — 实例模板与创建时下载（2026-12-13）

**状态：源码移植，未编译、未运行。** 参照 `git show 9119acc19:launcher/{InstanceList.cpp,InstanceTask.cpp,ui/dialogs/NewInstanceDialog.cpp}` 及相应安装任务，逐项比对 `cb2a6215d`。上游没有 Luna 的 `LauncherApiInstances.cpp`，也不再使用 Luna 基线中的 `InstanceCreationTask.cpp`，因此保留本地多存储、无界面交互和创建服务，不整文件替换。

## L09

- `NewInstanceDialog` 在 `PageContainer` 构造前创建复选框，模板目录存在时默认选中，缺失时禁用。Windows 扫到符号链接时显示权限提示。服务端任务隐藏该选项。`extractTask()` 将 `copyTemplateDir()` 传给原任务，不改变 `targetStorePath()`。
- `InstanceStaging::childSucceeded()` 在首次提交前调用 `InstanceTask::applyTemplate()`；定时器只调用 `commitWithRetry()`，不会重放模板。新实例等待提交重试时可取消，停止定时器并走 `destroyStagingPath()`。构建任务失败或取消不应用模板。模板复制本身是同步操作，不提供中途取消；大目录耗时待实测。
- `InstanceList::copyInstanceTemplate` 写入实际暂存区的 `minecraft`，仅存在 `.minecraft` 时使用后者，与 `MinecraftInstance::gameRoot()` 一致。普通文件冲突以模板为准，保留隐藏项和空目录。此分支 `FS::copy` 缺少 `copyDirectories`，且在 Windows 强制跟随链接，所以此处单独复制链接本身，不穿过目标链接或 junction，拒绝模板包含暂存目录的递归布局。复制不完整走 `warnings`，仍提交实例。原地覆盖更新不叠加模板。
- 原版兼容存储绕过 `InstanceStaging`，在私有 MMC 暂存树导出前应用一次。保留原始版本配置的目录包直导分支不改写原始 JSON/JAR，若请求模板则明确返回跳过警告。

## L10

- 基线的 `InstanceCreationTask` 无条件构造下载序列，下载失败会使创建失败。现在由 `InstanceTask::downloadFiles()` 先 `saveNow()` 刷新组件，再按单次覆盖值或 `DownloadGameFilesDuringInstanceCreation` 决定是否构造 `MinecraftLoadAndCheck` 和更新步骤。关闭不等于离线：版本元数据、加载器、整合包自身安装和原版导出必需的解析仍会运行。
- 原版、特殊加载器、Flame、Modrinth 经 `InstanceCreationTask` 接入；ATLauncher、FTB、Legacy FTB、FTB App 导入把实例所有权移交任务，避免下载期间引用局部对象。`InstanceImportTask` 向两种嵌套创建任务传递下载选项。未给普通目录复制、Technic 或服务器额外引入游戏下载。
- 可选游戏下载失败记录 `logWarning` 并继续提交，界面和 API 读取 `warnings`；创建本身和整合包必需文件失败仍失败。对话框任务在下载阶段使用 `Skip`，终止下载后仍创建；API 新建任务显式取消则等待序列结束后发 `aborted`，不提交。原地更新可能已经删除旧文件，下载阶段只允许跳过，不承诺回滚。保留子任务、步骤、速率和进度转发。

## 接口及衔接

`instance.create`、`instance.import`、`modpack.install`、`modpack.ftb-local.import` 支持两个可选布尔字段：`copyTemplateDir`（API 默认不复制，桌面导入未传时保留对话框选择）、`downloadGameFiles`（缺省跟随全局设置）。例如 `{"version":"1.20.1","name":"TemplateTest","targetStoreId":"mmc","copyTemplateDir":true,"downloadGameFiles":false}`，需使用实际可写的 Store ID。未新增任意模板路径参数。

- Application 由主负责人注册 `TemplateDir="instance-template"`、`TemplateDirBookmark=""`、`DownloadGameFilesDuringInstanceCreation=true`。另请在 `Q_OS_MACOS` 启动书签预热块中与 `JavaDir` 并列读取 `m_settings->get("TemplateDir");`（上游 `9119acc19:launcher/Application.cpp:982`）。
- MainWindow 继续传递 `extractTask()` 返回的同一对象和 `targetStorePath()`，保留现有导入交互和成功警告展示。打开模板目录时允许创建目录；LauncherPage 读写上述目录和下载设置即可，不要再触发下载或重复复制。

## 验证边界

指定源码 `git diff --check` 退出 0（部分已有 LF/CRLF 提示）。用 Python 静态断言检查复制与重试分离、取消清理调用顺序、开关先于更新任务构造、四个独立安装路径的实例持有、两个嵌套任务传参和四个 API schema，均通过。没有使用旧 CLI 结果证明新实现。

待联调：独立数据根和非默认存储下验证模板缺失/取消勾选/覆盖冲突/空目录/链接权限/提交重试；开关关闭与单次覆盖时核对实际网络请求；注入游戏下载失败并检查成功警告；比较桌面跳过、API 取消的唯一终态及 `.tmp` 清理；原版兼容导出和保留原始配置直导分别检查模板和客户端摘要。L09、L10 运行验收仍待测。
