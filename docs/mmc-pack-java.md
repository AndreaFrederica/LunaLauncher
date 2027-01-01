# MMC 整合包的 Java 版本声明

Luna 支持在实例根目录的 `mmc-pack.json` 中增加可选的 `java` 对象。保留已有的 `components` 和 `formatVersion`。下面是一个声明示例，具体版本应以整合包的测试结果为准。

```json
{
  "formatVersion": 1,
  "components": [
    { "uid": "net.minecraft", "version": "1.21.1", "important": true }
  ],
  "java": {
    "recommended": 25,
    "compatible": [21, 25]
  }
}
```

| 字段 | 含义 | 省略时的行为 |
| --- | --- | --- |
| `compatible` | 允许启动的 Java 主版本，必须为非空正整数数组。会替换组件、加载器和 MC 默认规则产生的列表。 | 保留原有兼容列表。 |
| `recommended` | 自动选择时优先使用的主版本，必须是允许列表中的正整数。 | 保留原有选择顺序。 |

只允许 Java 25 时写 `"java": {"compatible": [25]}`。仅调整已有兼容版本的优先级时可以只写 `recommended`。推荐版本不会扩大允许范围，也不会排除其他允许版本。重复版本会去重。空数组或含非法值的数组会被整体忽略，越界的推荐值也会被忽略，日志中会记录警告。

启用自动切换后，实例手动路径和全局固定的兼容路径优先。之后优先查找本地推荐版本，再使用其他兼容的本地 Java。只有找不到兼容安装且启用了自动下载时才尝试下载。自动下载依赖运行时元数据和平台支持。用户仍可选择忽略 Java 兼容性检查。

实例级 `java.diagnose` 返回生效的 `compatibleMajors`。有有效推荐时，`recommendedMajor` 会同时返回，推荐版本在列表中排第一。编辑组件并保存时，Luna 保留原始 `java` 对象。

## 旧版 Meta 源

旧源无需增加字段。没有整合包声明时，Luna 优先读取已有的 `compatibleJavaMajors` 和 `compatibleJavaName`。主版本列表缺失或为空时，再读取 Mojang 的 `javaVersion.majorVersion`。两者都没有时，按加载器和 MC 版本兜底。仅有主版本列表时保留原列表，不会将多个版本缩减为一个。

如果源没有提供推荐版本的下载条目，Luna 会尝试列表中的其他兼容版本。源缺少整个 Java 下载目录时，Luna 会警告并检查已配置的 Java，仍然执行兼容性判断。

这是 Luna 对 MMC 格式的扩展。原版 Prism 不读取此字段，重新保存组件时可能移除它。不要依赖此字段向其他启动器传递强制要求。
