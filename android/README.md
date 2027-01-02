# Luna 12 Android adapter

The baseline is Luna 12 at b3a7f3375. The complete adapter directory comes from
codex/android at 2e3dbf63d (tree 396469b20a0b3cb966b5f96690b7907246703e24).
Its internal README describes the old host. The old Classic Activity, QtWindow
override, desktop UI changes and generated launcher jars are outside this port.
The adapter still contains a legacy mouse callback and links Qt Widgets.
Only the JavaProbe and LaunchProcess interface headers are needed from the
shared platform layer for this standalone target.

## Windows build

Use Qt 6.7.3 with Android kits and the matching host kit, Android SDK platform
35, build-tools 35.0.0 and NDK 27.0.12077973. Set ANDROID_HOME to the SDK
and LUNA_QT_ROOT to the directory containing android_x86_64, android_arm64_v8a,
android_armv7 and msvc2019_64. NDK_HOME and QT_HOST_PATH override the defaults.

    pixi run --locked android-boundary-check
    pixi run --locked android-adapter x86_64
    pixi run --locked android-adapter arm64-v8a
    pixi run --locked android-adapter armeabi-v7a

The shared library is android/build/<abi>/libluna_android_bridge.so.

## x86_64 debug probe

The probe uses the original adapter Activity and a separate application ID.
It needs Qt6Android.jar in the dex input because QtCore initializes QtNative
when the bridge is loaded. The stock jar works without a patched QtWindow.

Set LUNA_ANDROID_RUNTIME_ASSET_ROOT to the parent of a reviewed runtime/
directory containing asset-manifest.json and per-ABI files. The task verifies
the external tree and packages only the x86_64 JRE entries. Without this
variable the probe builds with empty runtime slots and cannot start a JVM.

    pixi run --locked android-adapter-probe
    adb -s SERIAL install -r android/build/probe/LunaAdapterProbe.apk
    adb -s SERIAL shell am start -S -W -n org.lunalauncher.adapterprobe/org.lunalauncher.android.LunaActivity --ez probeJreAsync true --es jreRoot /data/user/0/org.lunalauncher.adapterprobe/files/runtime/x86_64
    adb -s SERIAL shell pidof org.lunalauncher.adapterprobe
    adb -s SERIAL logcat -d --pid=PID -s LunaLauncher:I

Replace SERIAL and PID with the emulator serial and returned process ID.
For user 0 expect runtime-jre ok, an OpenJDK version and a finished job with
exitCode 0. The probe is shell-launched and has no launcher icon. This checks
the JNI/JLI path only. It does not start the Luna Application, Tauri or a game.

## Luna 12 NeoUI APK on Windows

The Tauri Activity owns the WebView. A private bound service in the
":launcher" process runs the shared Luna 12 Application in headless MCP mode.
The two processes use a Unix socket under the app files directory. There is
no Classic Activity. Rotation is handled by the same Activity. The mobile
styles use the default PCL shell and reflow the home page at 620 CSS pixels.

Initialize the Git submodules. In addition to the Qt kits above, use Android
SDK 36, JDK 17 or newer, rustup with x86_64-linux-android and
aarch64-linux-android targets, and MSYS2 with bash, curl, tar, coreutils,
make, sed and Perl. Set JAVA_HOME, ANDROID_HOME and LUNA_QT_ROOT. Set
MSYS_BASH if bash.exe is outside C:/msys64/usr/bin. The first package build
checks the SHA-256 of the OpenSSL 3.5.10 source archive, then uses NDK clang
to build libssl_3 and libcrypto_3. To rebuild these explicitly run

    pixi run --locked C:/msys64/usr/bin/bash.exe scripts/android_tls.sh x86_64 arm64-v8a

For that standalone command set NDK_HOME to the NDK directory first.
Build the web assets once, then run the packaging tasks serially because
Tauri generates one shared Android project.

    pixi run --locked webui-assets
    pixi run --locked android-backend x86_64
    pixi run --locked android-neo-apk x86_64
    pixi run --locked android-backend arm64-v8a
    pixi run --locked android-neo-apk arm64-v8a

The debug packages target API 26 and newer. On an x86_64 test emulator use

    adb -s SERIAL install -r android/build/LunaNeo-x86_64-debug.apk
    adb -s SERIAL shell am start -W -n org.lunalauncher.neo/.MainActivity
    pixi run --locked node scripts/android_neo_smoke.mjs SERIAL

Run the smoke check once in each orientation after the WebView loads. It
checks the mounted page, document width, headless runtime, private data root,
instance list and account list. Add --catalog to check the Minecraft catalog
response, which can be cached. For a separate network check, choose the
option to configure Java later, finish setup, then open Download and verify
that Minecraft versions load. The adapter JVM probe remains separate. The
NeoUI APK does not yet run a game JVM, GLFW input or a renderer. Desktop
window commands and desktop media import have no Android implementation.
