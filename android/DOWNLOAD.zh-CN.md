# Android 的 Luna.Download

APK 将现有的 libraries/Luna.Download 项目编译为 NativeAOT 共享库。默认设置 DownloadBackend=2，LunaDownloadFallbackToQt=false。升级保留已有设置。如果以前手动选了 Qt，请在设置菜单的「下载引擎与镜像」中把「下载引擎」切回「Luna .NET 下载器（NativeAOT）」。

## 构建

在 Windows x64 上准备 Android 构建环境、.NET 10 SDK 和可用的 NuGet 源。构建脚本用 NDK_HOME 下的 Clang 和 LLVM 工具，下载对应架构的 Bionic 运行库与 Windows 主机编译器。升级时一起更新 scripts/android_luna_download.py 中的 VERSION，并重新验证两个 ABI。

```powershell
pixi run --locked android-neo-apk arm64-v8a
pixi run --locked android-neo-offline-test x86_64
```

单独更新下载库时可运行以下命令。只编译 Qt 后端的任务不会更新 APK 中的 .so。

```powershell
pixi run --locked python scripts/android_luna_download.py x86_64 android/build/download-test
```

APK 每个 ABI 需要 libLuna.Download.so、libssl_3.so 和 libcrypto_3.so。android/neo/download_ssl.c 只在下载库内部重定向 OpenSSL 库名，并在未显式指定 SSL_CERT_DIR 时使用系统 CA 目录。保留 HTTPS 证书校验。

## 验收

在测试设备的全局游戏设置里临时打开远程测试。将下列序列号改为该设备的 adb 序列号。命令示例适用于 PowerShell 7。

```powershell
node scripts/android_remote.mjs emulator-5576 call download.diagnostics
node scripts/android_remote.mjs emulator-5576 call component.catalog '{"forceReload":true}'
node scripts/android_remote.mjs emulator-5576 call download.diagnostics
```

检查刷新操作成功，nativeEnabled、nativeLoaded、nativeHttp 为 true，nativeLoadFailed 为 false，routes 中 .NET 的 metadata 计数增加。首次请求前 nativeLoaded 可能为 false。缓存命中无法证明发生过网络传输。测试后在设备上关闭远程测试。
