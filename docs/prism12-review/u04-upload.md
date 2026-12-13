# U04 补测：Classic 截图上传期间的目录变化与取消

## 2026-12-14 复核

六个上传场景全部通过，见 classic-p02.txt 的 shotUploadWorkflow。

## 初次审核

**状态：已写两份候选片段并静态核对，未整合、未构建、未执行。** 下表是预期断言，不是通过记录。没有访问 Imgur 或其他真实服务。`u04.md` 中已通过的五项不包含本组，`cases.csv` 状态不变。

## 为什么另测

- 旧基准 `cb2a6215d` 的 `launcher/ui/pages/instance/ScreenshotsPage.cpp:383,422–442,463–485` 读取 `selectedRows()`，单图和多图均有 aborted 提示和 `m_uploadActive` 生命周期。此处是 `git show` 源码对照，未运行旧版。
- 升级树同文件 `309–321,344–443` 先把第 0 列选项映射为文件信息，再确认并执行单图 `NetJob` 或多图 `SequentialTask`。`ScreenshotsPage.h` 的 `apply()` 取反上传标志。`tests/classic/Screenshots.inc` 的确认测试拒绝上传；`tests/classic/Imgur.inc` 的 classic 分支自行组装任务。两者都没有让截图页在真实上传对话框嵌套事件循环内接收文件变化。
- `launcher/screenshots/ImgurAPI.cpp` 在请求体工厂执行时打开图片、生成相册表单。文件信息快照不等于字节快照：尚未打开的文件被删应失败，已经生成相册请求后删源图不应使成功响应失效。

## 整合位置（留给宿主维护者）

在 `tests/ClassicWorkflow_test.cpp` 现有 include 后、类定义前加入 `#include "ShotUploadIncludes.h.part"`。在 `ClassicWorkflowTest` 的 `private slots:` 加入：

```cpp
void shotUploadWorkflow_data();
void shotUploadWorkflow();
```

在 `#include "classic/Screenshots.inc"` 旁以文件作用域加入 `#include "ShotUploadWorkflow.cpp.part"`。片段依赖现有宿主的 Qt、Application、BuildConfig 等头和临时 profile；不是独立可执行文件。后续用集成后的宿主选取 `shotUploadWorkflow`，或 `shotUploadWorkflow:delete-queued` 等单行。使用 `QT_QPA_PLATFORM=offscreen`、独立进程及临时 profile，不并行共享应用网络设置。非 offscreen/minimal 会跳过，跳过不计通过。

## 回环与同步条件

1. 仅生成临时红 A、蓝 B 和新增绿图。确认前把应用网络管理器代理设为只断开、不转发 CONNECT 的本机随机端口，要求该端口命中为零。并发设为 1，禁用自动和手动重试，下载后端设 0。作用域退出恢复设置、代理、对话框属性和离屏剪贴板文本。
2. 真实触发 `actionUpload`，校验 Warning、默认 No、Yes/No 后点 Yes。利用 `ProgressDialog::execWithTask()` 排队启动的时序，在该页进度框的同步 Show 事件遍历 `getSubTasks()`；每个任务必须尚未启动，单图应有 1 个 image，多图应有 2 个 image 和 1 个 album。核对原 URL 后替换请求 URL 和管理器，不改 BuildConfig。专用管理器只允许本机随机端口的两种 POST，其他目标改投本机 blocked 并判失败；替换授权为合成值，不自动跟随重定向。
3. 本机服务按 Content-Length 拼完整请求，检查 PNG 原始字节、标题、图片不重复、相册必须带两枚对应的合成 deletehash。以**收齐请求但未发响应**为挂起点，不靠固定睡眠。此时根任务仍运行，进度框可见，`apply()` 为 false，剪贴板哨兵不变。每行都新建 PNG，等待实际模型按路径找到它，再用选区模型改选新图；不缓存行号，不模拟鼠标穿透模态框。

| 数据行 | 挂起时的额外动作 | 预期 image / album POST | 预期结果 |
|---|---|---:|---|
| `refresh-single` | A 请求挂起；覆盖未上传 B，等待缩略图中心蓝变紫 | 1 / 0 | 仍返回 A 的链接，不上传新增图 |
| `delete-queued` | 由首包 PNG 确定另一张，删除尚未打开的排队文件，等模型移除再放行首包 | 1 / 0 | 首图成功，下一请求在发包前失败，错误含被删文件名；无相册 |
| `delete-album-source` | 相册 POST 已收到，删除 A，等模型移除再响应 | 2 / 1 | 相册成功，剪贴板写入 ID 为 U04 的相册链接 |
| `cancel-single` | 单图等待响应时点击真实 `skipButton` | 1 / 0 | 单图任务取消 |
| `cancel-first` | 两张中的首图等待响应时点击取消 | 1 / 0 | 队列停止，不发第二图或相册 |
| `cancel-album` | 两张成功，相册等待响应时点击取消 | 2 / 1 | 相册请求取消，不发布成功链接 |

逐行核对根任务只发一次 `finished` 且成功、失败、取消互斥；校验底层请求终态、提示标题和图标、剪贴板、最终文件与列表、选区、上传和删除动作可用及 `apply()` 恢复。取消行不给响应，必须观察到客户端断开；失败或取消不得覆盖哨兵。成功提示中的链接只比对文本，不打开。15 秒看门狗走失败清理，不能代替点击取消通过断言。

**边界：** 删除指临时目录的外部 `QFile::remove`，不调用系统回收站，不声称用户能在模态框后操作删除按钮。未测正在读写的文件被强删、请求体传输到一半取消、多路并发、真实网络或系统剪贴板。后续需要实际验证 Qt Show/排队次序、Windows 文件监听与文件句柄释放、取消后断连及非模态提示时序；不能据此关闭 U04。
