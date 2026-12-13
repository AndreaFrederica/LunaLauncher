# FTB 在线安装：两处目标路径补检

**状态：Windows Qt 回归 ftbInstallDestinations 38 行通过，无跳过。** `evidence-platform.csv` 中 FTBPackInstallTask 的遗漏是修复前记录。`ftb-local.import` 及离线拒绝远程安装的 API smoke 均不经过这两处写入，不能作为本次通过证据。

## 与上游及任务状态对照

`git show 9119acc19:launcher/modplatform/ftb/FTBPackInstallTask.cpp` 的普通下载、受限模组复制分别在约 309、384 行使用 `FS::getSafePathInRoot`。本树没有该接口，不能用会清理路径的 `FS::PathCombine` 代替边界检查。保留本树 `Net::Request`、实例生命周期及 L10 下载开关，未修改头文件。

- `launcher/modplatform/ftb/FTBPackInstallTask.cpp:64` 的 `stagedFilePath` 从已有暂存目录逐段检查 `.minecraft`、相对目录和单个非空文件名。不预先折叠 `..`；目录允许空、`.`、重复分隔符和相对反斜杠。拒绝根路径、盘符/冒号、父段、NUL、尾点/空格、文件名夹带分隔符及 Windows 设备名。暂存根、已有中间段及目标不得为符号链接或 junction；中间段和文件类型不可冲突。
- `downloadPack`（351–387）：只处理非 serverOnly 且 URL 非空的条目。逐项检查后创建请求，整个循环结束才启动 NetJob。任一非法项同步失败退出，不启动同批先前已排队的请求。
- `copyBlockedMods`（约 423–450）：未匹配项跳过；匹配项按 `targetFolder` 和 `name` 同检。只复制文件，建父目录、源文件或复制失败均终止；`QFile::copy` 不覆盖已有目标。不同于上游仅记录复制 I/O 失败，这里将其报告给调用方。已复制的合法文件不在本函数内回滚。
- `onModDownloadSucceeded`（389–400）：完成下载后先关闭可取消状态。上游用 bool 返回值；本树保留 `void copyBlockedMods()`，利用 `Task::emitFailed` 先切到 Failed 再发 `failed`、`finished` 的顺序，仅 Running 才继续 `downloadFiles()`。两个阶段入口均忽略终态后迟到的成功回调。可选游戏下载实际启动时由 `InstanceTask` 重新开放取消。

## Qt 回归

`tests/classic/FTB.inc` 已接入 `ClassicWorkflow_test.cpp`，通过测试翻译单元内的成员指针注入解析结果及 Running 状态，直接调用真实 Qt 槽，不调用会访问 FTB 服务的 `start()`。每行独立 `QTemporaryDir`，普通下载正例使用本地 `file:` URL，关闭可选游戏下载。

- 两条路径各 17 个通用数据行，Windows 各加设备名一行；复制另加源缺失和不覆盖两行。包含根目录、嵌套目录、父段、绝对路径、文件名、目录类型冲突、目录链接和叶链接。无创建链接权限时相应行跳过。非法下载前插入合法请求，断言立即失败且首文件未写；同时检查未匹配和 serverOnly 项跳过、暂存区外哨兵和正例内容。
- 检查终态、失败理由、终态后 abort 返回值及重放成功回调后的信号计数。`Task` 自身会抑制重复成功信号，所以还用 `SaveProbe` 统计 `InstanceTask::downloadFiles()` 入口的 `saveNow()`（`launcher/InstanceTask.cpp:134`）：失败 0 次，成功 1 次。
- 未覆盖真实服务、解析/交互匹配、外部下载后端、活动下载取消、完整安装回滚及实际 junction 夹具。检查的是验证时的目录状态，不保证能抵御并发替换路径组件。
