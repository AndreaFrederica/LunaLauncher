# L09 / L10 / L11 Classic UI 对接（仅源码）

对照上游 `9119acc19` 与 Luna `cb2a6215d`。本次只动 MainWindow、LauncherPage、AppearanceWidget 和 InstanceView 构造时的背景初始化。没有构建、运行 GUI 或提交，不据此关闭运行用例。

- L09：LauncherPage 的 Folders 增加 `templateDirTextBox`、`templateDirBrowseBtn` 和标签 buddy。现有 Luna 实例存储 UI 不变，使用空闲的第 0 行。选择已有目录后用 `FS::NormalizePath`，取消不改文本。主窗口 Folders → Instance Template 经自动连接槽调用 `DesktopServices::openPath(..., true)`。
- L10：独立 Instance Creation 分组读写 `DownloadGameFilesDuringInstanceCreation`。MainWindow 不直接触发第二次下载，不接管子任务终态。
- L11：沿用 `InstanceView::activated`，按激活索引 ID 解析实例，开启时和显式 Edit 共用 `canEdit`、编辑窗口及错误提示，不可编辑不退回启动；关闭走原 `activateInstance`。不额外连接 `doubleClicked`。与上游相同，平台单击激活样式和键盘产生的 activated 也遵循该分流，显式 Launch 不受影响。
- `EnableCat` 总开关由 AppearanceWidget 单独加载和保存，LauncherPage 不再读写该项，`TheCat` 仍由 Meow 控制。关闭清除 TheCat 并隐藏动作；重新开启不会自动显示图片。主窗口初始化、全局设置应用、背景包变化统一走 `updateCatState`。移除列表构造时仅凭 TheCat 提前创建画笔的路径。外观页的 enableCatCheckBox 联动 catSettingsBox（透明度、缩放）和背景预览；保留 Luna 主题中心按钮、目录刷新与主题状态事件。

- LauncherPage → Tasks 分别读写 `NetworkRetryLimit`（自动重试，上游默认 2）和 `NumberOfManualRetries`（手动重试，Luna 默认 1）。两个数字框均允许 0。设置注册及 NetJob 执行逻辑由主线负责。

## 依赖边界

- Application 注册 `TemplateDir="instance-template"`、`DownloadGameFilesDuringInstanceCreation=true`、`EditInstanceOnDoubleClick=false`、`EnableCat=true`；保留 `TheCat=false`。上游在 Q_OS_MACOS 注册 `TemplateDirBookmark=""`，同时在启动恢复目录访问权限时和 JavaDir 一起读取 TemplateDir。SettingsObject 按 Dir 后缀处理书签。
- 后台由 Darwin 对接 `NewInstanceDialog::extractTask()` → `setCopyTemplateDir(copyTemplateDir())`，上游 `InstanceList` 按 `shouldCopyTemplateDir()` 和 TemplateDir 执行复制；Luna 当前 `InstanceTask` 已声明 `applyTemplate()`，复制入口和时机由后台决定。`InstanceTask::downloadFiles()` 已按任务覆盖值优先、全局开关兜底读取，不需 MainWindow 再设置覆盖值。Luna 保留 `newInstDlg.targetStorePath()`、`instanceFromInstanceTask` 的导入交互与取消、带目录的 `wrapInstanceTask`，后台需覆盖实际存储路径。模板冲突、取消清理、下载失败/跳过仍需联合运行验证。

静态核对：解析三个 .ui，检查新增控件唯一性、tab 顺序、文件夹网格及菜单动作、自动连接槽声明与实现、设置读写。模板控件、下载和双击控件文本与上游相同；实例列表鼠标释放和双击处理与两个基线相同，MainWindow::addInstance、显式 Launch 与 Luna 基线相同。复核任务网格不重叠、两个重试控件独立绑定、外观页 catSettingsBox 与上游 XML 一致。限定文件 git diff --check 无空白错误。
