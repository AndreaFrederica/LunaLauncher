# LunaLauncher 独立更新器

使用仓库的 Pixi 环境构建。执行 pixi run build-webui release 时，Meson 通过 [构建脚本](../../scripts/build_luna_updater.py) 生成一个含 CPUI 的 Rust 可执行文件。它仅从自身目录加载启动器已有的 Luna.Download.dll、libLuna.Download.so 或 libLuna.Download.dylib。动态库使用 .NET 10 NativeAOT 构建，用户无需安装 .NET。目标平台为 x64 和 arm64，分别在对应架构的系统上构建。

## 检查与下载

- 使用 `--dir` 指定启动器数据目录。更新器从 lunalauncher.cfg 读取代理、语言和下载设置。显式 HTTP 和 SOCKS5 代理配置出错时检查失败。
- `--check-only` 仅检查，退出码 100 表示可更新，0 表示当前版本已满足要求，1 表示错误，2 表示取消。
- `--json-releases` 返回可安装的版本及其资产。加上 `--pre-release` 包含预发布版。发布信息来自 GitHub Releases 网页和平台清单。
- `--download-only` 通过 luna_download_start_v2 下载到数据目录的 cache/updates，校验长度和 SHA-256 后退出。可用 `--install-version TAG` 指定目标。验证过程中请保留 `--download-only`，否则符合条件的更新会进入安装流程。
- 交互模式下主线程运行 CPUI，后台线程通过进程内通道接收版本选择、暂停、继续与取消操作。版本信息通过 luna_http_start 获取。首次解析 latest 时关闭自动重定向，读取 GitHub 返回的标签后再请求清单。检查、列表及仅下载模式不需要图形环境。

## 安装边界

Windows 将 Setup 复制到独立临时目录，重新校验后启动。安装壳等待更新器进程退出，系统随之释放下载库。Linux AppImage 和 Portable 交给仅处理本地文件的 lunalauncher_install_worker，保留原有的备份、健康检查和回滚。Flatpak 与发行版软件包交由包管理器更新。macOS 使用 app-zip 清单，验证包签名和版本后替换 .app，保留旧包。临时签名只能验证完整性，不能证明发布者身份。现有工作流通过 macos-arm64 单独生成 macOS 包和清单。

## 测试

- `pixi run cargo test --release --locked --manifest-path libraries/Luna.Updater/Cargo.toml` 使用 CPUI 离屏渲染测试按钮和协议。
- `python -B tests/updater_web_smoke.py --exe build-meson-webui-release/launcher/lunalauncher_updater.exe --online` 在 Windows 上检查真实发布列表与无效代理处理。
- `python3 -B tests/appimage_packaging_test.py` 在 Linux 上检查 AppRun 分发和最低 glibc 要求。
