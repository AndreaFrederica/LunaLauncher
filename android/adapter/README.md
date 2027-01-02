# Luna Android platform adapter

This directory contains the Android specific layer for Luna Launcher. It is
kept separate from `launcher/` so the desktop `Application`, CLI and both UI
frontends remain the shared composition root. The adapter is a host boundary,
not a second launcher core and not a FoldCraft compatibility layer.

The Android tree intentionally has two platform-facing directories:

```text
android/adapter/   reusable Android services and JNI/native contracts
android/qt-classic/ thin QtActivity and androiddeployqt packaging host
android/app/       standalone probe package for adapter development
```

`android/qt-classic` is kept outside this adapter because its Activity must
depend on Qt's Android bindings. The reusable adapter must remain buildable by
the probe package and usable by a future Neo host without acquiring a Qt
dependency. Both hosts consume the same files from `android/adapter`; neither
contains a copy of `Application`, account state, instance state, or launch
policy.

## Responsibilities

The adapter owns the parts that cannot run on a desktop Qt process. A host
Activity supplies the lifecycle callbacks, while the adapter owns the
platform-facing contracts and implementations:

- one Activity/Surface lifecycle contract and surface-size notifications;
- Android input normalization (touch, physical keyboard, mouse/pointer capture,
  wheel and gamepad) and the IME `InputConnection` bridge;
- optional virtual keyboard/mouse controls rendered over the same Surface;
- EGL/GLES/Vulkan capability probing and future loader/linker hooks;
- app-private storage, SAF URI grants, clipboard, TTS and permission calls;
- ABI-specific runtime asset discovery and validation for JRE, LWJGL/GLFW,
  SDL/OpenAL and GL4ES/MobileGlues payloads.

`RuntimeAssets` reads `assets/runtime/asset-manifest.json`, selects the first
supported Android ABI, reports component availability through
`runtime.assets`, and stages only manifest-listed files through
`runtime.asset.stage` after SHA-256 verification. Hosts can stage a complete
component with `runtime.asset.stageComponent`, or stage and load one verified
native library with `runtime.asset.loadNative`. The checked-in ABI slots are
intentionally empty until redistributable runtime builds and their licenses are
available; the loader contract is ready before those payloads are added. Native
loading uses the adapter's `android_dlopen_ext` path and retains handles for the
host lifetime. This is deliberate: Java `System.load()` invokes `JNI_OnLoad`,
while SDL/LWJGL game-side libraries may export JNI symbols for the separately
launched JVM and must be opened as ordinary native libraries.

Production hosts can call `RuntimeAssets.stageAvailableComponents()` with the
ordered set `jre`, `lwjgl`, `jna`, `sdl`, `openal`, `glue`. Empty component
slots are returned as `skipped`; populated slots are copied and verified in the
same app-private ABI root. This keeps the host independent of which optional
compatibility payloads a device ABI actually ships.

The repository includes a Pixi-only importer for the Amethyst component/AAR
layout. It is metadata-only unless `--copy` is explicitly supplied, so a
reviewer can inspect hashes and licenses before adding third-party binaries:

```text
pixi run android-runtime-manifest-check
pixi run python scripts/android_runtime_manifest.py \
  --source _research/amethyst-android \
  --output android/adapter/src/main/assets/runtime/asset-manifest.json \
  --copy
```

The importer maps LWJGL Java/native files, SDL, OpenAL and graphics glue by
ABI, records SHA-256 and source members, and preserves AAR license files. It
does not claim that an OpenJDK/JRE payload exists unless an extracted JRE root
is explicitly supplied. A JRE can be added per ABI without repacking it:

```text
pixi run python scripts/android_runtime_manifest.py \
  --source _research/amethyst-android \
  --jre-root x86_64=_memprobe/jre17-x86_64 \
  --output _memprobe/luna-runtime/runtime/asset-manifest.json \
  --copy
```

The importer flattens JRE symlinks into ordinary APK asset files, preserves
the OpenJDK layout (`bin/`, `lib/`, `conf/`, `release`), records every SHA-256,
and leaves other ABI slots unchanged. The Android native shim recognizes both
the Amethyst/Pojav ABI-specific `lib/<abi>/jli/libjli.so` layout and the
AngelAuraMC OpenJDK layout with `lib/libjli.so`.

For a reviewed staging tree, set `LUNA_ANDROID_RUNTIME_ASSET_ROOT` to the
directory containing `runtime/` before the Qt build. The Gradle host then
replaces the checked-in runtime subtree, preventing duplicate asset names:

```text
$env:LUNA_ANDROID_RUNTIME_ASSET_ROOT = "D:/reviewed/luna-runtime"
pixi run cmake --build build-android-x86 --target apk -j 4
```

`src/main/cpp` is compiled into the production Qt Android entry library and is
also consumed by the standalone Android probe app. The Qt Activity calls the
same host lifecycle aliases after Qt loads `libLunaLauncher_<abi>.so`; this
integration does not copy the launcher `Application` or account/instance/task
state.

The adapter also implements the platform-neutral `JavaProbe` contract used by
`JavaChecker`. It captures the JLI-launched JVM's stdout and stderr through
non-blocking pipes, so Android Java compatibility checks use the same parser as
desktop without putting JNI, file-descriptor, or JLI details in `launcher/`.

The Android `LaunchProcess` implementation uses the same pipe transport for
`LauncherPartLaunch`: it supplies JLI's required `argv[0]`, forwards complete
stdout/stderr lines as `LaunchProcess::log`, drains trailing bytes before the
exit state, and accepts the shared stdin handshake (`launch`/`abort`). It also
sets `luna.embedded`; the shared Java launcher returns `luna.exitCode` instead
of calling `System.exit`, which would kill the host Activity. A real instance
launch is still a separate end-to-end regression because it also requires a
staged Minecraft instance and graphics compatibility runtime.

The JRE shim is intentionally called only after the Qt host has loaded that
library. A missing runtime is a testable failure rather than a silent fallback:

```text
adb shell am force-stop org.lunalauncher.android
adb shell am start -S -n org.lunalauncher.android/.LunaQtActivity \
  --ez probeJreShim true \
  --es jreRoot /data/user/0/org.lunalauncher.android/files/missing-jre
# LunaLauncher: JRE launch rejected: no libjli.so ...
# LunaLauncher: jre-shim -2
```

For a real launcher task the host must use the asynchronous pair
`launchJvmAsync()`/`pollJvm()`. The native side owns the worker thread and
returns a JSON state (`starting`, `running`, or `finished` with an exit code),
so the Activity and the shared Qt event loop remain responsive. This keeps the
Android execution boundary in the adapter; the shared `Application` will only
submit a platform-neutral launch request when the runtime and game transport
are wired in.

## Amethyst-derived boundary

The implementation is intentionally shaped after the reusable platform pieces
from Amethyst-Android: `SDLActivity`/`SDLSurface` lifecycle, SDL
`InputConnection`, `CallbackBridge`, pointer capture, custom controls, EGL
loader and JRE/native asset loading. Luna keeps its own event protocol and
resource ownership. Amethyst UI, account logic and game-launch policy are not
imported.

| Amethyst concern | Luna adapter boundary | Luna owner |
| --- | --- | --- |
| Activity + Surface | `android/qt-classic` host and adapter JNI | Qt Android / `Application` |
| SDL/GLFW callbacks | normalized `InputEvent` queue | launcher input consumers |
| IME and composing text | Android `InputConnection` | Classic/Neo API field editor |
| custom controls | `InputOverlay` settings and Android overlay view | shared settings |
| EGL/GLES/Vulkan hooks | `luna_android_compat` capability/shim API | per-game runtime |
| JRE/LWJGL/SDL assets | `runtime/<abi>` manifest and checksum loader | instance launch task |

The adapter is deliberately incremental. A real JRE or graphics shim is only
enabled after its ABI, license, checksum and Minecraft-version compatibility
metadata are present.
