# Prism 12 复核：认证响应与用户名皮肤导入

分支 `luna12-integration`。对照 `11.0.2` → `9119acc19` 及 Luna 工作区。本文更新 `recheck-ntp.md` 与 `recheck-retained.md` 中关于 Parsers 的初审结论，未改决策 CSV。仅静态审查；没有另开构建、运行测试、访问账号或提交。正在进行的构建是否已读取本轮文件未知。

## 用户名导入的三种结果

上游 `9119acc19:launcher/ui/dialogs/skins/SkinManageDialog.cpp:443` 在对话框内调用 Result 解析器；Luna 把同一流程放在 [SkinRequests.cpp](../../launcher/minecraft/skins/SkinRequests.cpp#L126)，由 Classic 和 API 共用。不能直接拿上游同名文件覆盖 Luna 的导入逻辑。

| 输入 | 解析与后续行为 |
|---|---|
| 非对象、缺少身份字段、缺失或类型错误的 properties、损坏/空的 Base64、解码后不是对象、缺失 textures 对象、存在但格式错误的 SKIN/CAPE 或非法 URL | `parseMinecraftProfileMojang` 返回带字段或阶段信息的错误，原输出不变。RPC 报告解析原因，不设置下载 URL。不会用默认皮肤掩盖损坏数据。 |
| 有效身份和 properties 数组，但数组为空或只有其他属性 | Luna 明确区分为解析成功、没有可下载皮肤；成功结果清除旧皮肤和披风。用户名导入返回独立的无皮肤提示，不下载也不安装。上游在没有纹理载荷时返回错误，这是本地有意差异。 |
| 有效载荷中有 textures 对象但没有 SKIN（包括空对象或仅披风） | 沿用上游按 UUID 选择 Steve/Alex 默认 URL 与模型，仍可下载；这与缺少整个纹理属性不同。 |
| 显式 SKIN 且 URL 合法 | 读取实际 URL，只有 textures.minecraft.net 升级到 HTTPS。自定义皮肤无 model 时使用 CLASSIC，不因 UUID 随机选 SLIM；slim 仍由安装阶段归一化。有效 CAPE 继续使用会话服务器的占位别名，安装时仍按可用披风过滤。 |

UUID 查询仍要求 32 位十六进制 ID，用户名格式、ForceQt、临时目录及安装前校验不变。`RPCSink::finalize` 返回解析错误，`Request.cpp` 将原因交给失败信号，`SequentialTask` 终止后续任务。Classic [SkinManageDialog.cpp](../../launcher/ui/dialogs/skins/SkinManageDialog.cpp#L416) 的错误标题改为中性标题，不再把所有失败标成用户名不存在；API `LauncherApiDomains.cpp` 仍走现有等待、取消和错误返回逻辑。未修改上传、删除或披风切换请求。

## 逐文件与调用方

- [Parsers.h](../../launcher/minecraft/auth/Parsers.h)：与 `9119acc19` 声明一致。五个响应入口接收 `const QByteArray&`，仅 Mojang 会话 profile 解析改为 `Result<>`。原调用者不再需要可变副本。
- [Parsers.cpp](../../launcher/minecraft/auth/Parsers.cpp)：用本地非抛异常的 `Json::requireObject(bytes, ...)` 和 `requireIsType<T>`。Xbox、登录令牌和两条 profile 路径在完整解析后写回；移除响应原文调试输出。整数使用 Qt 整数转换，拒绝非整数和超范围值；保留权益 `items` 必须为数组，空数组表示有效但无权益。未引入新的账号类型或持久化格式。
- `MinecraftProfileStep` 属于已登录账号路径，不使用会话服务器默认 URL。缺少 skins、空数组或没有活动皮肤可成功；损坏的活动条目失败，走已有软失败分支，不用半成品覆盖已有账号。已有相同身份/URL 的缓存复用、LocalYggdrasil 快照恢复和 GetSkinStep 跳过空 URL 不变。XboxUser、XboxAuthorization、LauncherLogin、Entitlements 的 bool 调用方式不变。Yggdrasil、UnifiedPass、离线及 MSA 账号扩展未替换。
- **rollout**：11.0.2 的专用解析器要求 `feature == "msamigration"` 且 `rollout` 为 JSON bool，错误提示却称其为字符串。静态搜索未找到调用者或需迁移的同名账号持久化字段。按 9119acc19 删除 `parseRolloutResponse` 与仅供其使用的 `getBool`，不把 rollout 解释为授权或皮肤状态，也不删除独立的 `GoneOrMigrated` 状态。

## 验证边界

已检查头文件与上游的文本一致性、旧符号引用及限定路径 `git diff --check`。在 [tests/classic/Skin.inc](../../tests/classic/Skin.inc#L320) 的 `skinSyntheticProfileAndTextures` 扩充断言：错误原因与输出不污染、空属性、默认皮肤、错误 SKIN、无模型的自定义皮肤、HTTPS 规范化、登录态空皮肤与坏活动皮肤、权益错误类型与空数组。原有合成 SLIM、披风和回环下载断言保留。**这些用例已写入但未运行**；真实远端返回、错误对话框、API 错误文本、登录刷新和快照恢复仍需要后续验证。
