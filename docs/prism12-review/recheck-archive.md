# Archive Result 复核（luna12-integration）

对照 `9119acc19` 文件快照。仅检查源码和调用点，未构建、未运行测试、未提交。工作区已有 Reader/Writer 的 `Handle` 与 Export 的 `Result` 迁移，本轮在其上补齐错误链。此记录独立于其他 recheck 文档。

## 接口和错误链

- `ArchiveWriter::open/close/addFile`（三个重载）返回 `Result<>`。包含文件、条目和可用的 libarchive/QFile 诊断；检查短写与结束条目。关闭前取得诊断，`release()` 后只释放一次，释放后不再读取句柄。`openDiskWriter` 返回带错误的磁盘 writer，`finishDiskWriter` 传出目录属性收尾错误。保留 `createDiskWriter()` 兼容调用。
- `ArchiveReader` 增加 `parseResult`、`File::skipResult`、`File::writeFileResult`，保留 bool 回调/写入接口及 `readAll`、`goToFile` 的 Luna 签名。读取块错误取自 reader，写入错误取自 writer。`finish_entry` 的 `ARCHIVE_WARN` 仍按兼容策略记录警告。没有把全部 Reader 消费者改成上游签名。
- `MMCZip::createModdedJar` 和 `extractFile` 返回 `Result<>`；`extractSubDir` 和两个 `extractDir` 返回 `Result<QStringList>`。`collectFileListRecursively` 仍为 bool。保留 JAR 逆序覆盖、过滤、`onFile` 进度/取消回调。单文件按完整目标文件路径提取。空归档由解析器确认，不凭文件大小判成功；指定条目缺失返回错误。
- `ExtractZipTask` 和 `ExportToZipTask` 的 future/watcher 携带 `Result<>`，成功与失败不再用可选字符串反向表示。取消由原子状态单独表示，等待工作线程收尾才发终态。并行解压保留首个失败；所有 worker 结束后再结束共享目录 writer。保留密码、独立 ZIP 分段、固实包/关联条目单路读取、路径与链接检查、`fileActivity`、近期文件、字节/文件计数和进度节流。
- 解压失败/取消仅尝试清理本次新增的普通文件，不承诺恢复已覆盖的文件、目录或链接。导出不是事务替换，写入失败可能失去旧输出；打开失败不再无条件删除目标。取消是协作式的，已经开始的单个条目可能需要写完。

## 外部移交（未在本轮编辑）

| 调用位置 | 迁移要点 |
| --- | --- |
| `launcher/modplatform/atlauncher/ATLPackInstallTask.{h,cpp}`、`legacy_ftb/PackInstallTask.{h,cpp}`、`technic/SingleZipPackInstallTask.{h,cpp}`（后两者同属 `launcher/modplatform/`） | 两个模板均用 `Result<QStringList>`；完成回调先排除取消，再检查 `.result()` 并传播 `.error()`，不能失败后继续下载。复查时三处头文件已由外部改为新类型。 |
| `technic/SolderPackInstallTask`、ATL 的 `extractDir`/`extractFile` | 若外层仍返回 bool，至少在转换前记录错误。 |
| `launcher/modplatform/LegacyJarModPack.cpp`、`launcher/minecraft/launch/ModMinecraftJar.cpp` | `open/addFile/close/createModdedJar` 分开判断，保留回调与错误上下文。 |
| `launcher/minecraft/online/Terracotta{,Download}.cpp`、`launcher/updater/prismupdater/PrismUpdater.cpp`、`launcher/minecraft/World.cpp` | `if (!result)`、`.has_value()`、`result->join()` 兼容；仅返回 bool 会丢失具体原因。 |
| `launcher/minecraft/launch/ExtractNatives.cpp` | 既有 `createDiskWriter` 和 bool `writeFile` 可继续用；若要向上返回详情可切换到 Result 入口。 |
| `launcher/InstanceImportTask.cpp` | 复查 `zipTask` 的 `finished` 进度槽：失败和取消也会发 `finished`，不能无条件将步骤标记为 `Succeeded`。 |
| `tests/ImportedClientProfile_test.cpp`、`tests/ThemePackage_test.cpp` | 写入 fixture 时验证 open、addFile、close；建议在失败分支显示 `.error()`。 |

## 待集成验证

1. 主启动器及独立 updater 均编译；检查 future/watcher、`LAUNCHER_APPLICATION` 条件编译和自定义 JAR 回调。
2. 正常/空 ZIP、损坏的 22 字节文件、错误密码、缺失条目、相同前缀目录、越界路径与链接、不可写目标、关闭失败。核对错误中是否能定位归档或条目。
3. 多文件并行 ZIP、固实 RAR、带密码整合包、嵌套世界与 Java 运行时子目录。核对 `fileActivity` 和最终进度；扫描、写入、收尾阶段分别请求取消，检查终态只发一次、输出清理及旧文件保留边界。
4. 带附加文件/排除项/符号链接的导出、取消导出、JAR 覆盖顺序与回调取消。确认写入失败不会被后续关闭错误覆盖。
