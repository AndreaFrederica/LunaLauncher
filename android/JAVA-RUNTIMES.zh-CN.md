# Android Java 运行时

在 Android 全局游戏设置中打开「管理 Java」，下载或导入运行时。实例可以继承全局设置，也可以单独指定。切换在下次启动时生效。

自动选择先看实例启动配置推荐的 Java 主版本，再按兼容列表查找。相同主版本优先使用内置 Java 17。缺少 Java 元数据时沿用内置版本。普通启动和试玩启动会先补齐游戏依赖。自动选择模式找不到兼容运行时时，启动器会按推荐主版本和设备架构下载目录中的 Android JRE，校验 SHA-256 和主版本，在独立进程中检测 JVM，然后继续本次启动。已安装的兼容版本可以复用。开发包的「离线测试」使用离线身份，仍允许联网补库和安装 Java。普通离线启动和本地认证回退不会自动联网。手动指定的运行时被删除时会提示重新选择。可手动选择同一主版本的不同构建。

## 包来源

- [AngelAuraMC 发布包](https://github.com/AngelAuraMC/openjdk-build-multiarch/releases/tag/download)提供 8、17、21 和 25。应用只下载当前架构的完整 tar.xz。上游使用滚动发布，替换文件后需要重新核对并更新 java-runtimes.json 的 SHA-256。校验失败不会继续执行。
- [Zalith Android OpenJDK](https://github.com/ZalithLauncher/Android-OpenJDK-Build/actions/runs/53007326531) 提供 Java 11 构建。GitHub Actions 产物会过期，需先解开外层 ZIP，选择对应架构的完整 tar.xz。安卓 ARM64 对应 aarch64。
- [FCL](https://github.com/FCL-Team/Android-OpenJDK-Build) 也维护 Android OpenJDK。启动器中分开的 universal.tar.xz 和 bin-ABI.tar.xz 各自都不是完整运行时，不能单独导入。
- 目前未核实 Java 16 的可用 Android 构建。导入器按目录结构和二进制架构检查，不限制主版本。

## 兼容范围

导入会执行包内原生代码，必须信任来源。检测进程使用与启动器相同的应用权限。支持包含 release、HotSpot server VM、JLI 和所需 AWT 库的完整 Android JRE。架构检查后，在独立进程加载原生库并执行 JVM -version。成功后按归档的 SHA-256 安装到应用私有目录。LWJGL、OpenAL 和渲染器仍由 APK 提供。

JVM 检测只覆盖运行时加载。Android 启动器读取实例主类、JVM 参数、类路径和游戏参数，仍只支持标准认证。LWJGL 3.4 系列选用 Android 3.4.1 运行库，其余沿用 3.3.3。加载器能启动不代表 SDL 窗口、输入和渲染已经通过游戏测试。
