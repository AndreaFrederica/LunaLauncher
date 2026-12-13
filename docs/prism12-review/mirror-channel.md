# P05 · Classic Modrinth 镜像忽略发布通道

## 2026-12-14 回归

`tests/classic/MirrorChannel.inc` 共 11 行通过。 见 `classic-l01.txt`。

## 早期审核记录

状态：仅静态核对并准备回归片段。未构建、未运行，以下是测试预期，不是通过记录。未修改生产代码。

## 旧树与升级树

- `cb2a6215d` 的 `launcher/modplatform/modrinth/ModrinthCheckUpdate.cpp` 在 `loadIndexedPackVersion` 后直接检查下载 URL，没有按发布通道复核。若镜像返回哈希不同的可下载主文件，旧逻辑可能直接接纳并移除该哈希，错过后续加载器的合格版本。此为源码推断，不是旧版实测。
- 升级树 `ModrinthAPI.cpp:86–119` 向 `/version_files/update` POST 哈希、算法、游戏版本、可选加载器和非空 `version_types`。`ModrinthCheckUpdate.cpp:119–208` 解析每个哈希的版本后再次核对通道。不匹配时只前移迭代器，不加入更新或依赖，也不删除哈希；命中后才删除。
- **继续寻找的范围是下一个加载器**。这里的回包是哈希到单个版本的映射，不是项目历史版本数组。`checkNextLoader()` 在所有轮次结束后对每个未命中资源发 `checkFailed`，整个任务仍成功完成。无加载器时仅查一次；不会自动请求同一加载器的历史版本。

## 整合及观测点

`tests/MirrorChannelIncludes.h.part` 放头文件区。`tests/MirrorChannelWorkflow.cpp.part` 提供 `mirrorChannelUpdates_data()` 和 `mirrorChannelUpdates()` 两个 `private slots` 的类内定义。沿用当前拆分结构时，在 `ClassicWorkflowTest` 声明两槽，并将定义加上 `ClassicWorkflowTest::` 后移入对应的 `.inc`。本次未改宿主或集成清单。

使用临时 `ResourceFolderModel`、内存中的已安装资源与预置 SHA-512 元数据，启动真实 `ModrinthCheckUpdate`。将自定义镜像指向本机随机端口 `/v2`；服务端收齐 POST 正文后按轮次返回固定结果，刻意忽略 `version_types`。退出时恢复镜像、重试和代理。仅建立更新候选，不启动下载。

每轮核对路径、方法、哈希集合、算法、游戏版本、加载器及通道字段；空通道要求省略字段而非发送空数组。除缺项及同哈希对照外，回包都是有效主文件、非空 URL、不同 SHA-512，防止因文件不可用而误判通道过滤有效。再核对完成次数、失败资源身份、旧哈希、下载版本 ID、通道及依赖项目和版本 ID，不依赖 QHash 遍历顺序。

| 数据行 | 预期 |
| --- | --- |
| `beta-then-release` | Fabric 的 beta 被拒，Forge 的 `ReLeAsE` 归一后入列；只有第二轮版本进入依赖 |
| `unknown-then-beta` | 允许 release、beta；未知 `preview` 不得入列，第二轮 beta 命中 |
| `missing-then-release` | 首轮缺少哈希，第二轮继续并命中 |
| `batch-retry-only-rejected` | A 被拒、B 首轮命中，第二轮只请求 A，最终各一条更新与依赖 |
| `batch-partial-failure` | 仅 B 有更新与依赖，A 两轮均被拒，仅 A 报一次失败 |
| `all-rejected` / `empty-mirror` | 两轮都不合格或都缺项，零更新、零依赖、一次资源失败，无恢复 URL |
| `loaderless-rejected` | 不发送 `loaders`，一次不合格后结束，不虚构第二轮 |
| `empty-filter-accepts-alpha` / `first-hit-stops` | 空通道允许 alpha；限定 release 时首轮 release 也立即结束 |
| `already-current` | 第二轮合格文件哈希等于已安装哈希，无更新但保留当前版本依赖，不报失败 |

未覆盖：真实外网、重新计算本地文件哈希、下载落盘、依赖安装、Luna API、浏览页及同加载器历史版本回查。Classic 该接口不提供当前文件的独立日期基准，通道匹配不等于防日期降级；本组不能证明较新 beta 不会被较旧 release 替换。
