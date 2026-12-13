# JSON 迁移 F01

设置映射：Json.cpp 的 toMap 复用字节对象入口，解析失败仍返回空 QVariantMap，保留 MinecraftInstance 的环境变量读取及 MinecraftSettingsWidget 初始化行为。JavaUtils.cpp 的 getPinnedPath 直接读取 Result<QJsonObject>，不把数字、布尔值转换为路径；损坏时继续自动选择。编辑保存侧仍需区分无效数据和合法空对象，不可用 toMap 的空值回退覆盖原始配置。未运行验证。

字节入口：Json.h、Json.cpp 新增 requireObject(QByteArray) 和 requireArray(QByteArray)，共享带长度检查、解析偏移和根类型诊断的 Result 文档解析。TranslationsModel.cpp 直接传递对象错误，不再捕获 JSON 异常。尚未迁移的 requireDocument 调用方暂时从同一解析结果转换异常；待全部迁完后合并入口。FS::read 异常及下载接口另行追踪。未构建或运行验证。

TranslationsModel.cpp：readIndex 先构造独立语言表，完整校验后才合入默认语言表，失败继续扫描用户和安装目录。保留 ! 优先级、ja_KANJI 和下载地址检查，补 en_US@pirate、en_US@uwu、zh_Hant_HK；格式版本错误报告实际版本，语言字段带键名。FS 和文档读取仍待迁移，下载任务待 Request 阶段。尚未验证损坏索引及本地优先顺序。

ServersPage.cpp 同步重入：先移出旧批次再中止，持有局部引用到中止返回。组装新批次期间不逐行发信号，全部行重置后一次通知视图；中止或通知导致模型销毁、再次刷新时不启动过期批次。空列表不启动任务。待合入后验证重入刷新、删除末行及移动中的结果回写。

Classic ServersPage.cpp：刷新前先递增批次，避免旧批次同步取消回写；QPersistentModelIndex 跟随 beginMoveRows 移动，删除、模型重置、越界、地址变化或批次失效时不回写。LauncherApiServers.cpp 等待超时后中止尚未结束的栈任务，保留原超时文案。ServerPingTask.h 显式启用 Task 的取消路径。逻辑取消与底层连接销毁不同，未验证运行时释放顺序。

查询生命周期：Task::start 允许取消后重启。ServerPingTask 每次执行分配新编号，解析成功、连接成功和两种失败路径均检查编号及运行状态；对象清理连接独立，不受编号限制。LauncherApiServers 的 8 秒定时器只退出等待循环，不能据此断言已取消。Classic 的行号捕获和新旧任务之间的回写隔离需另审，编号仅隔离同一任务的重复执行。未运行验证。

ServerPingTask.h 的 m_outputData 确认为 Luna API 必需：LauncherApiServers.cpp:146 创建栈任务，:157 将原始对象复制为结果，:162 补充 onlinePlayers。ServersPage.cpp:445 创建堆任务，:452 只读人数。不能采用上游移除原始字段的修改。任务开始时同时重置原始对象和 -1 哨兵；成功回调在发送 succeeded 之前填充两者。尚需检查取消、超时和重启期间迟到的回调。

ServerPingTask.cpp：players 对象与 online 整数通过 Result 串联。正常零值直接返回；缺键、类型错误及负数记录警告并回退到零，不把负数当成尚未查询的 -1。保留原始响应和成功通知。McResolver、McClient 的 finished 清理绑定自身，仍由任务持有。ServerPingTask.h 暂保留 m_outputData，待核对所有消费方及任务销毁时序后决定是否移除。未运行验证。

Boolean 与 Url 两组重载返回 Result。ModrinthPackIndex.cpp 两处 primary 显式取值，保留单文件优先；OneSixVersionFormat.cpp 保留 volatile 缺省；PrismUpdater.cpp 分别读取 draft 和 prerelease；ATLShareCode.cpp 保留 selected 和 error 的 false 值；FTBPackManifest.cpp 分离 compressed、featured、clientonly、serveronly、optional。五个文件仅审阅这些调用点，外层仍需改为直接传播错误。ModrinthInstanceCreationTask.cpp 下载 URL 保留宽松模式，未切换到严格校验。未构建或运行验证。

命名入口：在 launcher 和 tests 下的 .cpp、.h 未找到 requireJsonValue、requireDouble、requireDateTime、requireByteArray、requireDir、requireUuid、requireVariant 的直接调用。以上七组值与字段重载直接返回 Result，保留名称和参数。Array、Object、String、Boolean、Integer、Url 仍需逐个核对消费者，最终删除前一组抛异常的宏定义。未验证其他扩展名和间接调用。

字段数组入口已改用 requireIsType<QJsonArray>(parent, key, field)。缺键由字段重载报告，非数组由 QJsonArray 特化报告；元素仍按完整路径及下标校验。JavaMetadata 两处 TRY_INTO 分属不同代码块，均使用对象字段重载，未再调用抛异常的 requireObject 辅助函数。命名辅助函数和文档读写仍未迁完。

类型层：requireIsType 的值、字段及 13 个特化返回 Result，数组直接传播元素错误，JavaMetadata 改用共享对象校验。整数先检查有限值、整值与 int 范围，字节数组先校验字符串。旧命名辅助函数仅在尚未迁移的调用边界转换 JsonException，后续消费者迁完移除；运行验证待合入后执行。

数组元素校验保留 requireIsType 的原始错误原因。传入的字段路径已经包含元素下标，不再用通用类型错误覆盖预期类型。此处异常捕获仅用于尚未迁移的标量校验，待统一改为直接传播 Result。

数组校验阶段：`Json.h` 的 requireIsArrayOf 两个入口返回 Result，共享逐元素检查；缺键、非数组和元素类型错误分开报告，元素错误带字段和下标。`Json.cpp` 的字符串列表保留失败返回空列表。`meta/JsonFormat.cpp` 的 packages 与 versions、`modplatform/modrinth/ModrinthInstanceCreationTask.cpp` 的 files 先检查再消费，失败进入各自原有异常路径，不使用部分列表。上述文件只审阅了数组相关段落。下一步将 requireIsType 改为 Result 并直接传递详细错误，随外层解析器移除三处异常转换。未运行验证。

对照 Luna cb2a6215d 和维护快照 9119acc19，以下为部分审阅，尚未完成调用方迁移。

- `launcher/Json.cpp`：两版均在检查二进制标记时直接比较固定字节数。补长度前置条件，短输入交给 Qt 解析。错误保留来源和 Qt 原因，增加字节偏移；写字符串列表改为常量引用。文件读写仍依赖 FS，需与其错误返回值一起改造。
- `launcher/Json.h`：上游将文档、对象、数组、字段和列表校验转为 Result，删除 JSONValidationError 别名。旧调用方仍直接取值或捕获异常，不能只替换声明。迁移列表需区分缺键、非数组和元素类型错误，保留字段上下文。
- `launcher/java/JavaMetadata.cpp` 与 `launcher/minecraft/OneSixVersionFormat.cpp`：前者已返回 Result，后者仍转回旧异常。完成公共对象校验后统一传播，保留可选字段缺省值、文件名和运行时下标。

合入后验证：空输入、1 至 3 字节的合法和非法输入、完整二进制标记、UTF-8 多字节错误位置、错误根类型和缺键。上述均未运行。


## 本轮逐文件审阅记录 2026-12-13

- `launcher/Json.cpp`、`launcher/Json.h`、`launcher/Result.h` 及所有当前源码调用点已静态核对。四组旧命名入口 `requireArray`、`requireObject`、`requireString`、`requireInteger` 继续在边界抛出 `JsonException`，避免破坏 Luna 现有 `try/catch (JSONValidationError)` 路径。Result 型入口的 Boolean、URL、数值、日期、字节、目录、UUID、Variant 和字段数组调用点已逐一确认，错误均在消费前判断或通过 `TRY_INTO` 传播。
- `launcher/Json.cpp` 修复 `parseUntilGarbage` 的确定性空指针解引用。头文件允许 `error == nullptr`，实现现在使用局部错误对象，并在没有尾部垃圾时清空调用方提供的 `garbage` 输出。新增 `<cstring>` 使 `memcmp` 依赖显式，短二进制输入的长度检查继续保留。
- `launcher/java/JavaMetadata.cpp`、`launcher/java/download/ManifestDownloadTask.cpp`、`launcher/meta/JsonFormat.cpp`、`launcher/minecraft/OneSixVersionFormat.cpp`、`launcher/modplatform/modrinth/ModrinthInstanceCreationTask.cpp`、`launcher/translations/TranslationsModel.cpp`、`launcher/ui/pages/instance/ServerPingTask.cpp` 以及布尔字段调用方均已核对。未把 `value_or` 引入需要区分错误和合法空值的路径。
- 本轮没有编译或运行测试。F01 仍为待测，需在源码清单完成后验证空 `error` 参数、尾部垃圾提取、短输入、错误根类型、字段缺失、整数越界、Result 错误传播和 Luna 旧异常路径。
