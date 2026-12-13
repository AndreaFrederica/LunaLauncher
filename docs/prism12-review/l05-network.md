# L05：认证网络故障与服务不可用

## 2026-12-14 回归

`tests/classic/AuthNetwork.inc` 20 行分类、28 行认证步骤和取消后重试均通过。范围为合成数据。 见 `classic-l01.txt`。

## 早期审核记录

**2026-12-13，源码审阅与补齐。仅静态检查，未构建、链接或运行。** 本记录不替代 `account-runtime.md`，也不把既有二进制的账户刷新或取消结果记作本次通过。

## 对照与取舍

对照 `git show 9119acc19:<路径>`。上游 `launcher/net/NetUtils.h:47–59` 将服务器类 Qt 错误以及 Xbox 拒绝 IP 时出现的 `ContentAccessDenied` 视为服务不可用（另见 `0a3adb791`、`d71cfc33a`、`88cc8cd9f`）。`AccountData.h:122` 记录错误；Xbox 用户、XSTS、Minecraft 登录与档案步骤传播，`LaunchController.cpp:247–259` 区分离线窗口标题与说明。

升级树原来只在部分步骤看 HTTP 500 阈值，丢失 Qt 服务错误及离线原因，普通离线名提示一律归因于断网。本次在 `launcher/minecraft/auth/AuthNetworkError.h` 内分类，不改共享 `NetUtils.h`，不把所有 403 放宽为可离线。保留 Luna 的账号状态、购买校验、第三方服务约定及本地快照选择。

| 输入 / 步骤 | 实施与预期结果 |
|---|---|
| HTTP 500–599；无明确 HTTP 错误时 Qt InternalServerError、OperationNotImplementedError、ServiceUnavailableError、UnknownServerError | Service。可离线的刷新步骤进入 `STATE_OFFLINE`，显示服务不可用，有 HTTP 状态则带状态码。即使 Qt 报 NoError 也检查 HTTP。 |
| DNS、连接失败、超时等传输错误 | Network。可离线的刷新步骤保持 `STATE_OFFLINE`，提示网络故障，有 Qt 错误码则显示；不推断整台机器断网。 |
| XboxUser / XboxAuthorization 的 HTTP 403 或无 HTTP 状态的 ContentAccessDenied | 无结构化 `XErr` 才按服务不可用处理。XSTS 401 或含 `XErr` 的 403 保留 STS 专项处理；`processSTSError` 已发失败信号时直接返回，不再补发第二个失败。该区分是启发式，不能仅凭 403 证明 IP 受限。 |
| LauncherLogin、Entitlements、MinecraftProfile | Minecraft 登录接口的普通 4xx 为软失败。权益和档案 401/403 **仍硬失败**；档案 404 仍移除对应快照并进入无档案状态。解析失败不当成服务故障。 |
| Microsoft 浏览器 OAuth / 设备码 | 两类 OAuth 回调在 Qt 解析前仅读本次响应状态，不再 `readAll()` 消费错误正文。静默刷新网络/服务故障可离线，交互式 OAuth 和初次获取设备码的网络/服务故障为软失败。设备码轮询保留超时退避、pending、slow_down，暂时不可达时继续轮询。明确 OAuth 拒绝不按断网处理。 |
| Yggdrasil / UnifiedPass | Yggdrasil 登录及刷新 401/403 硬失败，404/405 保留端点诊断；其他应用错误不再冒充离线。档案 404 仍用基本资料。UnifiedPass 认证网络或服务故障保留软失败，不新增本地认证入口；元数据失败仍可用默认配置。多档案绑定仍依原流程要求成功。 |

## 状态、取消和交互

- `AuthStep.h` 持有本步骤的分类、Qt 错误及 HTTP 状态。`AuthFlow.cpp:155–208` 只接收运行中当前步骤的结果，先断开该步骤的完成信号，再切换状态。新流程清空 `AccountData::offlineReason`，只有离线终态在恢复快照后记录原因。分类说明进入任务状态、详情及账号错误信息；结构不含响应正文、令牌或地址，不写入账户 JSON 或快照。
- `AuthFlow::abort` 在调用步骤取消前断开完成信号，避免同步失败被当成凭据失效；移除设备码的重复取消连接。设备码先置取消标志再中止请求，忽略迟到的完成回调。沿用 `MinecraftAccount::authFailed` 的 Working → Unchecked 取消路径，不清除令牌。该保护针对流程终态，不保证所有底层传输均即时停止。
- `LaunchController.cpp:267–273,328–356,390,455–469` 将实际 `accountToCheck` 的原因复制到此次 `AuthSession`，不覆盖玩家账号；两个账号可能不同。Classic 的离线名与本地认证选择框、无界面的 input/select 和任务详情共用原因。显式离线、Demo、强制本地认证不使用自动降级文案。预给离线名时沿用原有免输入行为，选择本地认证仍须已有快照和用户确认。

## 验证边界

静查对照上游、`net/Request.cpp` 的最终 HTTP/Qt 状态、`AuthFlow` 状态机、`MinecraftAccount::authFailed` 以及启动交互；检查改动范围内 `git diff --check` 和新文件行尾空白。源码断言仅核对分类调用点、Xbox 特例范围、信号断开顺序、离线原因来源、窗口标题及未新增持久化字段，不是 C++ 编译或行为测试。

待新二进制验证：隔离目录下用合成请求分别覆盖无状态 DNS/超时、500/503/504、Xbox 403 有无 XErr、XSTS 401、权益/档案拒绝和 404、OAuth 拒绝与设备码轮询；核对终态仅一次、失败是否清令牌及下一次刷新无残留。另需验证有无快照、不同校验账号、Classic/无界面提示、显式离线名与取消。`tests/verify_local_account_refresh.py` 和 `tests/neo_launch_auth_regression.py` 可回归托管本地登录及刷新取消，但不能单独证明以上分类。未访问真实认证服务，未验证 Qt 信号实际顺序、翻译显示或游戏启动。
