# Meta 解析链复核 — luna12-integration / 9119acc19

范围：仅修改 `launcher/meta/` 内现有源码，另新增本记录。未改构建清单、外部调用者或格式组文件。未构建、未运行测试、未提交。以下行号为本次静查快照，以函数名定位为准。

## 外部衔接

- **待处理：`launcher/api/LauncherApiCatalog.cpp:992`，`loadMetadata` 离线分支。** 现有 `try/catch` 不会拦截失败的 `Result<>`，直接忽略返回值会把结构错误的 JSON 标记成 `Local`。保留严格离线、文件打开失败和 JSON 语法检查，替换原 `try/catch` 为下列代码。也可在文件打开后直接检查 `entity.parseBytes(file.readAll(), file.fileName())`，此时删除原有 JSON 解码，避免双重解析。不要改走可能发起网络请求的通用加载任务。

```cpp
if (auto parsed = entity.parse(document.object()); !parsed) {
    error = parsed.error();
    return false;
}
entity.setLoadStatus(Meta::BaseEntity::LoadStatus::Local);
return true;
```

- **已见格式组接口对齐**：`OneSixVersionFormat.h:14` 和 `MojangVersionFormat.h:21` 都声明 `Result<VersionFilePtr>`。Meta 只调用 OneSix，传入文档、`uid/version.json` 和 `obj.contains("order")`。`OneSixVersionFormat.cpp` 已检查 `parseFormatVersion(root, false)`、`parseRequires`（包括显式 `"conflicts"`），并以整数 `1` 序列化。未验证两组联合编译。
- `launcher/minecraft/PackProfile.cpp:165,167` 已见外部改动：检查 `cachedRequires` / `cachedConflicts` 的 Result 并在旧边界转为 `JSONValidationError`，不再丢弃错误。
- `FS::read` 当前仍返回 `QByteArray` 并抛 `FS::FileSystemException`。`Meta::readMetadataFile` 是本组唯一异常适配点；若 FS 迁移为 Result，可删去该适配层。Luna 部分 Json 快捷函数仍抛异常，字段使用 `requireIsType<T>` / `requireIsArrayOf<T>`，字节流使用 `requireObject(QByteArray, ...)`。

## 实现与保留项

- `BaseEntity`、`Index`、`VersionList`、`Version` 的 `parse` 和 JsonFormat 入口返回 `Result<>`；`parseFormatVersion` 返回 `Result<int>`，0/1 归一到 1，仅在非必填时接受缺失字段。拒绝小数误转为 0。移除旧 `MetadataVersion`、`currentFormatVersion()` 和 `Meta::ParseException`。实体及依赖集合均完整解析后再合并，失败不写入半份依赖。
- 本地缓存和网络校验器共用 `parseBytes`。校验/解析失败清除文件哈希并复位加载状态，不会因哈希已匹配误报成功。保留在线 `forceReload`、ETag/时间戳清理、进行中任务复用、LocalYggdrasil 与原源回退、ForceQt、进度信息、Provider 分派和 Luna 的最新版本选择规则。
- Cleanroom / Outlands：Maven、缓存、ZIP、组件校验、备份和写入返回 Result；无效离线缓存直接失败。复用已校验的包和原始 pack 数据，保留候选源重试、冲突检查及失败恢复。元数据先解析后写缓存，写入失败会报告失败；已合并的内存内容不做事务回滚。`normalizeInstance` 保留原有独立 bool 接口。Legacy Fabric / LabyMod 仅在缺失时补 `formatVersion: 1`，解析失败传给任务。

## 验证边界

静态核对：JsonFormat 公共签名对照 9119acc19，三个派生实体错误转发、缓存成功条件、forceReload 与 Luna 路由、Cleanroom 回滚调用和特殊加载器失败分支；`git diff --check -- launcher/meta` 通过（有换行符提示）。未运行编译器或启动程序。

集成后建议验证：非法/缺失格式号、数组中途错误、OneSix 嵌套错误、哈希匹配但 JSON 无效、强制刷新与离线零联网、Cleanroom/Outlands 缓存损坏和写入失败恢复、Legacy Fabric/LabyMod 版本详情。
