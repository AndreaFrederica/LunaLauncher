# FTB App 本地导入复核（N01 / N04 / F01）

`luna12-integration` 对照 `9119acc19`。仅覆盖 `import_ftb` 的 PackHelpers 和直接调用者；不涉及 legacy_ftb 网络包、公共 JSON 接口、安装组件映射或构建清单。

| 路径 | 决策 |
|---|---|
| `launcher/modplatform/import_ftb/PackHelpers.h` | 两个路径参数改为 `const QString&`；`parseDirectory` 返回 `Result<Modpack>`，`legacyInstanceParsing` 返回 `Result<>`。显式包含本地 Result.h，保留 Modpack 布局和 Qt 元类型。 |
| `launcher/modplatform/import_ftb/PackHelpers.cpp` | 不用空包表示失败。区分目录、缺文件、非文件、打开/读取失败、JSON 语法与根类型、缺字段及类型错误。使用 Luna 的 `Json::requireObject(QByteArray, …)` 与 `requireIsType<T>` 传递错误，不将上游 Result 宏套到本地仍抛异常的同名重载。 |
| `launcher/ui/pages/modplatform/import_ftb/ListModel.cpp` | Classic 扫描只追加成功值；失败记录目录与原因，继续遍历。保留多路径与去重逻辑。 |
| `launcher/api/LauncherApiPacks.cpp` | `modpack.ftb-local.list` 跳过失败项，保留成功数组格式；`modpack.ftb-local.import` 在创建任务前返回解析错误与码 2。保留目标 Store、复制模板、图标和默认不下载游戏文件。 |

## 加载器和回退

- `instance.json` 必需。保留 `uuid`、`id`、`versionId`、`name`、`version`、`mcVersion`、`totalPlayTime`、`modLoader` 类型检查和可选 `jvmArgs`。按第一个连字符分隔，保留版本后缀；加载器名去空白、转小写后走 `getModLoaderFromString`。未知映射为零，不能当作有效 optional。
- 旧格式优先 `.ftbapp/version.json`，其次根目录 `version.json`。遍历 `targets`，检查对象、`name`、`version`，跳过 Minecraft 等非支持目标，取第一个 NeoForge、Forge、Fabric 或 Quilt；错误带目标下标。四种与本地 `PackInstallTask` 真正设置组件的分支一致。`folder.jpg` 与 `.ftbapp/logo` 回退保持不变。
- 兼容边界：直接调用旧解析器时缺文件返回错误；目录入口允许空 `modLoader` 且无旧文件（`tests/api_sidecar_smoke.py` 的本地复制夹具）。有效现代加载器不依赖旧文件。与上游只记日志不同，需要回退时已存在但损坏的文件会传出错误；非空加载器无法解析且旧数据不能补全时拒绝静默降级。空加载器且合法 targets 无匹配时仍允许无加载器实例。

## 验证边界

仅核对源码、直接引用、现有夹具与 `git diff --check`。未启动任何构建、未运行测试、未提交；正在进行的外部编译不作为本批验证依据。待运行：缺失/损坏 instance.json、错误整数、两种旧文件位置及优先级、混合大小写与带连字符版本、错误 targets、无加载器夹具、好坏目录混扫、单包 API 失败及成功复制后源目录不变。
