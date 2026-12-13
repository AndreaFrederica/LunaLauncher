# PackType：发布通道与 Modrinth 项目页

Windows offscreen ClassicWorkflow_test 共 157 项通过，包含本组 13 项。

## 对照与修复

- 旧树 `cb2a6215d` 的 `ModIndex.cpp` 直接按原字符串查小写键。升级树原有的 `normalizeReleaseTypes` 只覆盖列表入口，Modrinth 版本解析和 Packwiz 直接调用 `IndexedVersionType::fromString` 仍会漏掉 `BeTa`。现由直接入口统一小写查表，列表从有效枚举取规范名，保持首次出现顺序并去重。未知值仍无效，不额外接受空白或别名。
- 旧树 `cb2a6215d` 的 `loadIndexedPack` 对非空 slug 固定拼 `/mod/`。上游 `9119acc19` 的 `ModrinthPackIndex.cpp:128–131` 识别 `project_type`，且 `loaders` 或 `all_project_types` 数组包含 `datapack` 时优先判数据包；该版本上游页面仍固定 `/mod/`。本次采用其分类优先级，并单独修正页面路径。
- `Modrinth::projectResourceType` 与 `loadIndexedPack` 共用白名单映射：`mod`、`resourcepack`、`shader`、`datapack`、`modpack`、`plugin`。例如主类型 `mod` 且加载器含 `datapack` 时，页面为 `https://modrinth.com/datapack/example`。缺失或未知类型返回 `Unknown`，链接沿用 `/mod/`，不把任意类型字符串拼入 URL。无 slug 时清空旧链接。

## 整合与待验

`tests/classic/PackType.inc` 已接入 `ClassicWorkflow_test.cpp`。

- `packTypeReleaseChannels`：直接解析三种混合大小写通道、空值和非法值；检查列表去重和顺序；通过 `loadIndexedPackVersion` 解析带 `BeTa` 和单个主文件的本地 JSON。
- `packTypeProjectPages`：配套 `_data` 共 12 行。分别断言类型和完整页面 URL，覆盖详情、搜索命中、两种混合项目、仅加载器、其他页面类型、缺失和未知类型、错误数组形状。每行再检查 ID 选择和对象复用时无 slug 清空链接。

## 范围边界

升级树 `ModIndex.h` 的 `IndexedPack` 没有上游 `resourceType` 字段，本次不扩展结构；需要分类的调用方可对原始 JSON 调用 `projectResourceType`。不改变下载落点、版本加载器标志或本地资源分类。仅有提供方与 ID 的 `getMetaURL` 无法推断类型，仍沿用原回退路径；`ModrinthAPI.h` 的 LunaPost 分支仍覆盖为自有项目链接。未验证在线回包、浏览器跳转、Packwiz 导入或 LunaPost 实机行为。已有本地数据包测试与 URL 测试不能替代上述用例。
