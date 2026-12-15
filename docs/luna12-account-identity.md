# Luna 12 账户重构验收清单

## 身份与数据

- [x] 在 v3 原始记录中增加 lunaAccountId，读取时保留不同来源的重复角色 UUID。通过 internalId 暴露给现有客户端。
- [x] 增加和重登按来源和角色 UUID 匹配。本地动态端口不参与匹配。
- [x] 统一 API、异步任务、启动锁和实例绑定的账户解析。兼容引用有多个匹配时拒绝操作。
- [ ] Rust 快照存储从角色 UUID 迁移到独立账户键。过渡期对 UUID 冲突禁用共享快照。
- [ ] 验证多进程并发迁移及只读目录。

## 交互和启动

- [x] Classic 快速菜单、工具栏、侧栏、实例选择器和新建快捷方式统一显示角色与供应商。菜单切换及快捷方式参数使用 Luna 账户 ID。
- [x] r8 离屏 Qt 主窗口使用同名同 UUID 的四个合成账户，连续触发五次菜单项，核对按钮文字与选中的内部 ID。检查预设、自定义域名、本地服务、含 & 的名称及 Ctrl+数字快捷键显示。
- [x] NeoUI 客户端 6 项测试通过，包含所选账户暂时缺失后重新排序的场景。

- [x] 将微软资格和游戏身份分开，保留开发模式限制。
- [x] Qt 启动重登按来源打开窗口，限制原服务。统一托管本地账户来源显示。
- [x] 修复 PCL 子页不隐藏、HMCL3 首页引用错误及登录任务未返回账户 ID。
- [ ] 在真实 Qt 和各主题连续切换、启动两次、重启后验证角色与默认账户。
- [ ] 跨窗口列表延迟、撤销选择和删除后不静默换人。

## 验证边界

- [x] r8 编译出的 CLI 在独立运行目录通过 tests/verify_local_account_refresh.py 与 tests/neo_launch_auth_regression.py。
- [ ] 使用真实账户验证 LittleSkin 密码登录和多角色选择。公开元数据、手册及模拟 403 不能证明真实登录成功。禁止输出密码、令牌和未经筛选的响应正文。
- [ ] 检查统一通行证、LittleSkin Connect 和自定义服务的真实重登及游戏内身份。

## LittleSkin 传统登录核对（2026-12-15，r9）

- [官方客户端手册](https://manual.littlesk.in/yggdrasil/client) 允许邮箱和所属角色名。[Yggdrasil Connect 说明](https://manual.littlesk.in/feature/oauth-for-yggdrasil) 将传统密码接口列为仍可用、停止维护的接口。官方元数据 `feature.non_email_login` 为 true。
- 用合成数据向本地 HTTP 服务发送请求。本机 11.0.2-20261212 与 12.0.0-20261215r8 都 POST 到 `/api/yggdrasil/authserver/authenticate`，Content-Type 与 Accept 都为 application/json，agent、requestUser、用户名及含空白、中文和符号的密码一致，clientToken 均为 32 字符。两个版本收到 403 均提交了三次。r8 多一次 ALI GET。公开 API 根地址 GET 在两个版本的 User-Agent 下都返回 200，不能据此推断登录结果。
- r9 完整 LittleSkin 预设直连，裸域名仍走 ALI。Yggdrasil 认证和刷新直接使用单次 Net::Request，避免 NetJob 的下载重试覆盖首个响应。回归测试对 401、403、404、405、429 分别断言只有一次 POST。
- 尚无真实 LittleSkin 账户验证。重复请求可以加重限流，无法解释第一次拒绝。用户复测只需提供错误分类，不要分享密码、令牌或旧版本完整日志。
