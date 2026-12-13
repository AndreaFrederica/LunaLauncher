# 版本解析链复核：11.0.2 → 9119acc19

## 实现范围

- `launcher/minecraft/MojangVersionFormat.h`、`.cpp`：版本和库入口分别返回 `Result<VersionFilePtr>`、`Result<LibraryPtr>`，`readVersionProperties` 返回 `Result<>`。下载项、分类器、资源索引、库名、解压排除项、原生库表及规则数组的结构错误向上传递。保留 Luna 的 Java 回退：显式 `compatibleJavaMajors`、`compatibleJavaName` 优先；缺省时使用 `javaVersion.majorVersion`，仅在该主版本兼容时回填 `component`。
- `launcher/minecraft/OneSixVersionFormat.h`、`.cpp`：版本、库、模组和新旧 jarMod 入口返回 Result。检查格式版本、版本属性、库列表、启动参数、agent、主包及依赖解析结果；`conflicts` 显式指定独立键。库列表错误带字段和下标。保留旧 `MMC-absulute_url` 回退、双库列表警告和 Luna 的 Java 运行时解析；运行时条目失败包含文件名和 `runtimes[i]`。
- `launcher/minecraft/ProfileUtils.cpp`：`parseJsonFile` 继续返回 `VersionFilePtr`，用 `createErrorVersionFile` 承接解析失败，保留 JSON 语法错误的行列定位。调用该包装层不必改签名；`ProfileUtils.h` 本轮无需改动。

按本地 Json 接口使用返回 Result 的 `requireIsType`、`requireIsArrayOf` 等，避免混用仍抛异常的旧读取函数。原有可记录的 `ProblemContainer` 诊断不一律升级成解析失败。序列化接口不改。

## 外部调用点（只读复核）

下列行号对应收尾时的共享工作树。3 处生产调用和 6 处测试调用均已见并行适配，不是本轮修改。

| 文件及行号 | 观察结果 |
| --- | --- |
| `launcher/VanillaInstance.cpp:56` | 外部组件失败记录原因并返回空指针，成功解包。 |
| `launcher/api/LauncherApiComponents.cpp:276、487` | 编辑、导入均在写入或安装前返回解析错误，解包后校验 UID。 |
| `tests/MojangVersionFormat_test.cpp:16` | 版本往返测试检查结果后解包。 |
| `tests/Library_test.cpp:60、87` | Mojang 帮助函数用 `value_or(nullptr)`，会丢失错误文本；OneSix 用断言后解包。 |
| `tests/ImportedClientProfile_test.cpp:106、253、434` | 两处版本、一处库解析均检查结果后解包。 |

另：`launcher/minecraft/PackProfile.cpp` 的 `Meta::parseRequires` 和版本读取由用户负责；`launcher/meta/` 由另一组负责。两者均未修改。

## 验证边界

静态对照上游、检索直接调用点并检查差异空白。未构建、运行测试或提交。建议集成后覆盖错误库条目、仅含 conflicts 的补丁、无效运行时和 Java 显式配置与回退的优先级。
