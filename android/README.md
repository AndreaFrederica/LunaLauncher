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
