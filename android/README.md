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

Game packaging also needs three local source paths. Set LUNA_ANDROID_RUNTIME_ROOT
to the parent of runtime/asset-manifest.json (the verified Android Java 17,
LWJGL 3.3.3 and 3.4.1, OpenAL and licenses tree used by the probe). Set LUNA_AMETHYST_ROOT
to the Amethyst-Android checkout at 28d6e12d68121b7dd75f2e841058a6b7cdfe4a29
and LUNA_FCL_ROOT to FoldCraftLauncher at 965c23db648b6f2ac0690522f5db7dba4c1a6e95.
The build compiles the Amethyst EGL and input sources with the NDK public
loader, links the Luna adapter JLI implementation, verifies renderer hashes
and includes licenses under licenses/ inside assets/luna-runtime.zip. No
Minecraft client, account, or instance data is bundled.

For the standalone TLS command set NDK_HOME to the NDK directory first.
Build the web assets once, then run the packaging tasks serially because
Tauri generates one shared Android project.

    pixi run --locked webui-assets
    pixi run --locked android-neo-apk x86_64
    pixi run --locked android-neo-apk arm64-v8a

Each packaging task configures and builds its own backend mode. For a local
Android developer test, use the same prerequisites and web assets, then run

    pixi run --locked android-neo-offline-test x86_64
    pixi run --locked android-neo-offline-test arm64-v8a

These produce LunaNeo-<abi>-offline-test.apk in android/build. They use the
same app ID and debug signature as the corresponding standard package, so
installing with -r replaces the app and keeps its data. Use a test device
with an installed instance, cached libraries and no accounts. Disconnect
Wi-Fi and mobile data. Run the smoke check below with --offline-test.
Choose 离线测试 on Home and verify the game log shows
DeveloperOnly, the default restricted developer profile. The quick launch
does not save an account. Restore networking after the test. Reinstall the
standard debug package to return to the no-account demo flow.

The debug packages target API 26 and newer. On an x86_64 test emulator use

    adb -s SERIAL install -r android/build/LunaNeo-x86_64-debug.apk
    adb -s SERIAL shell am start -W -n org.lunalauncher.neo/.MainActivity
    pixi run --locked node scripts/android_neo_smoke.mjs SERIAL

Run the smoke check once in each orientation after the WebView loads. It
checks the mounted page, document width, headless runtime, private data root,
instance list and account list. Add --catalog to check the Minecraft catalog
response, which can be cached. For a separate network check, choose the
option to configure Java later, finish setup, then open Download and verify
that Minecraft versions load. Desktop window commands and desktop
media import have no Android implementation.

## Android launcher layout and physical input

The PCL shell uses the WebView's usable size in CSS pixels. At 760 × 520 or
larger, secondary navigation stays visible. At smaller widths or heights, use
the menu beside the top tabs for sections. The classic launch panel keeps the
launch button, Edit and More actions visible. Test phone portrait, phone
landscape and a tablet-sized window. Check that a real tap on the menu opens
the drawer, selecting an item closes it, and no content scrolls horizontally.
Run the smoke test with --sections on the PCL instance overview with the drawer
closed to check the menu hit area and sidebar visibility at each size.

GameDevices routes Android keyboard, mouse and gamepad events to the game.
No pairing UI is needed in Luna. Connect devices in Android. Keyboard input
includes common GLFW keys, modifiers and printable BMP characters. The mouse
uses absolute coordinates for menus and pointer capture for relative movement
while GLFW grabs the cursor. Press Android Back to show the overlay controls.
Physical input works with the touch overlay hidden. The layout editor returns
keyboard and mouse control to the WebView while open.

One physical gamepad shares GLFW slot 0 with the virtual pad. Buttons are
combined and an active virtual stick overrides that stick's physical axes.
FCL's SDL Android bindings (derived from the ZL2 external surface bridge)
are staged from the pinned checkout. The game process initializes SDL3
gamepads, publishes the current Surface and size, and forwards physical
joystick axes and buttons to SDL as well as GLFW. A consumer must use the
packaged SDL library in the same process. GLFW owns rendering and text
input. No SDL video main loop or automatic keyboard emulation is provided.
Check both sticks, hat and analog
triggers, then unplug while holding a button and verify neutral values.
In a vanilla test world check mouse menu clicks, relative look, scroll,
WASD, Space, E and Esc with the overlay hidden. Confirm that disconnecting a
keyboard releases held keys and losing focus releases all input.

## Web touch controls

Tap the controller and slot number near the top of the game. Choose a slot,
编辑 to edit, or 隐藏 to hide. Android Back opens a native menu even if the
WebView is hidden. 显示按键 restores it and 编辑按键布局 opens the editor.
Pause the game first if needed. Editing does not pause simulation.

Drag to move, tap to configure or delete, and use ＋ 按键 or ＋ 摇杆 to add.
Drag the lower-right handle to resize. The grid button toggles the 16 CSS
pixel grid. The magnet snaps control centers to the grid on drag. Turning
the grid off disables snapping. ↕ moves the toolbar out of the way.
源码 edits the current slot as a JSON
array. 应用 updates the draft. 保存 commits it to app-private preferences.
取消 drops the draft. 重置 restores this slot's preset in the draft.

In Instance > Overview > Android · 实例设置, set 按键布局 before launching.
跟随全局 (default) uses the existing shared slots and active selection.
此实例独立 copies all three slots and the active selection from the global
layout on first independent launch. Later edits, resets and slot changes
affect only this instance. Switching back to shared keeps the independent
copy for later. The overlay toolbar identifies the active scope. Visibility
and renderer overrides are independent of layout selection.

Test with two instances. Give A independent controls, select slot 2, move
and resize a button and save. B in shared mode should keep its original
slot and geometry. Start A in shared mode and check it matches B, then
switch A back to independent and verify its slot 2 edits return.

    [
      {"type":"key","label":"E","code":69,"x":12,"y":10,"size":46},
      {"type":"stick","mode":"wasd","x":13,"y":76,"size":116,"dead":18},
      {"type":"pad","label":"A","code":0,"x":90,"y":80,"size":46}
    ]

Centers x and y use viewport percentages. Size is in CSS pixels with compact
screen scaling. Optional fields include opacity and radius in percent, color
(#RRGGBB), bg (#RRGGBBAA), icon (jump, sneak, attack, use) or a 24×24 SVG
path in path. Up to 48 controls fit in each slot. JSON is data only.

Slot 1 uses eight-way WASD and slot 2 has separate keys. Key codes are GLFW
values or -1/-2/-3 for left/right/middle mouse. Slot 3 uses the shared GLFW
joystick 0 state. Modes left and right drive axes 0–3 with a radial dead zone
(dead in percent). Pad codes 0–14 are GLFW buttons. Codes 15/16 drive LT/RT
on axes 4/5 from -1 to +1. Select the keyboard slots for vanilla. A gamepad
consumer of the virtual controls must poll GLFW. Touch does not create a system or SDL device.

For device acceptance, verify that saving, restarting and switching slots
preserves edits. Try an invalid JSON edit and cancel. Check simultaneous
sticks, A and RT in glfwGetGamepadState, then check neutral values on lift,
focus loss and slot change. Confirm that the game still receives menu taps
and camera drags outside the controls.

## Tablet game window

On Android 8.1+ with smallest width at least 600 dp, the landscape game
opens in a floating Activity in the launcher's task. Drag its title to
move it or its lower right corner to resize. The top right button enters
fullscreen. Android Back opens the menu to restore the window. Smaller
devices and Android 8.0 start fullscreen. No draw-over-other-apps permission
is needed. The JVM remains in :game. Save and quit from the game itself.

## Renderer checks

Global and per-instance renderer settings apply on the next launch. The
default is Holy GL4ES. The following results are for vanilla 1.16.5 in
the x86_64 Android 36 Luna36 emulator with SwiftShader. They are not
benchmarks or predictions for physical devices.

| Renderer | Observation |
| --- | --- |
| Holy GL4ES | World visible, saved and quit |
| Krypton | World visible, saved and quit |
| MobileGlues + SFPEW | Black framebuffer, GL_INVALID_VALUE for vertex stride |
| MobileGlues + SFPEW + ANGLE | World visible, saved and quit, some menu textures missing |
| VGPU | White framebuffer even after joining a world |
| Holy GL4ES + ANGLE | Framebuffer status 0 during startup |
| Zink (Kopper) | Android linker could not resolve libcutils.so |

The ANGLE preset uses MobileGlues' own enableANGLE policy 3 in a
separate private directory. Verify the provider in the MobileGlues log
and check a rendered frame. A successful launch task alone is insufficient.
SDL gamepad initialization does not establish compatibility with a given
mod or a separate SDL binary bundled by it.

## Game launch and device acceptance

For PC-driven device tests see [ADB remote control and JSON scenarios](REMOTE.zh-CN.md).
Run `node scripts/android_remote.mjs --help` for commands.

The standard instance.launch task prepares the Minecraft classpath and game
arguments. The foreground Activity opens a private landscape :game Activity.
The game reads its one-shot request over files/game.sock and runs JLI on a
worker thread. The app-private file game-jre/.version tracks the runtime
archive digest. Logs are in the instance game directory under luna-game.log
and logs/latest.log. Android 11 and newer report direct JVM exits via
ApplicationExitInfo. Older Android versions can report an unknown exit code.

The current target is the vanilla Java 17 runtime using net.minecraft.client.main.Main.
A standard no-account launch uses the official demo mode and requires a locally installed
instance. Test with an installed vanilla 1.16.5 instance on an x86_64 AVD with
4 GiB RAM. Validate the package independently with

    pixi run --locked python scripts/verify_android_game.py android/build/LunaNeo-x86_64-debug.apk x86_64

1. Under Settings > Launch set Krypton and disable the touch overlay. In
   Instance > Overview leave both values inherited. Start the demo from Home.
   Confirm the game menu appears, then load the demo world and drag to look.
2. Return to the title and quit. Override the same instance with Holy GL4ES
   and enable touch controls. Confirm the new game process reports the
   override with adb -s SERIAL logcat -s LunaGame:I.
3. Move with W, open inventory with E, close it and pause with Esc. Test
   Android Back for the overlay toggle. Save the world and quit normally.
   Confirm that the launcher clears the running flag and reports success.
4. Reset either field independently to inherit its global setting. The
   instance settings key uses the instance UUID with a legacy ID fallback.

The test does not establish modpack, narrator or audio compatibility,
third-party sign-in, or compatibility with newer Java runtimes.

### Managed authentication on Android

Open Settings → Account Management → Authentication services → Luna local
authentication server. The desktop Yggdrasil service runs on demand from
the APK's native directory. Its database, signing key and caches stay in
the app's private Luna data directory. By default the listener uses a random
loopback port. Enable external connections only when other devices should
connect. Apply and restart reloads the listener and refreshes the user list.

The Android packaging task builds the server for the selected Rust target.
The APK verifier checks that libluna_yggdrasil.so is an executable PIE.
To smoke-test a fresh install, open the service, check that the user list
loads, then apply and restart with external connections disabled. Verify
that the list still loads and that the service exits with the launcher.

### SDL and Vulkan smoke test for 26.4.1

1. Start the game on a physical Android device with Vulkan support. Compare
   the Android Surface line in the launcher log with the landscape Surface
   dimensions. Check the game log for the actual graphics backend. A selected
   GL translation library can coexist with a game using native Vulkan.
2. Verify that the title is upright, then tap Options and use the overlay Esc
   button to return. Open the controller menu and toggle the mouse. Swipe to
   move the arrow over Options and tap elsewhere to click at the arrow tip.
   Switch back to direct touch, then quit from the title screen.
3. Check for shader initialization errors. The NDK SPIRV-Tools sources supply
   the version and options functions omitted from the bundled shaderc library.
   This test covers title screen interaction only. World input, other drivers
   and modded SDL loaders need separate tests.

### Physical device screenshots

With Luna GameActivity in the foreground, run

```sh
python scripts/android_game_capture.py DEVICE_SERIAL
```

The script saves six full-resolution PNGs ten seconds apart under
`android/build/captures/`. Use `--count 1` for individual checkpoints.
It checks foreground focus before and after each capture. A system dialog,
keyboard or notification may appear in a screenshot, so review images locally
before sharing. Collect the title screen, an interaction and the first frame
after returning from Home for each run. Check for missing textures, blocked
buttons and a frozen background. Check the launcher exit result separately.

### Android display sizing

Open **游戏画面 → 调整画面** in the Android launch settings or in an instance
overview. Instances inherit the entire display profile by default. Changes
apply on the next game start. Percentage mode scales the content area in
both dimensions (75% by default, about 56% of the pixels). The render size
is rounded to even pixels and clamped for small screens. Native mode keeps
the original size. A fixed size keeps its aspect ratio and can leave bars.

The preview shows a landscape screen. Drag the preview scene to position it
or its lower right corner to resize it. Window zoom is independent of the
render target. On tablets, percentage mode uses the current floating window
content area. Controls stay at display density across the entire host view.

For a 3200 × 1440 phone, a centered 1280 × 720 profile at 100% window zoom
should show a 2560 × 1440 image with 320 pixels of padding on each side.
Check the LunaGame log, the compositor source crop, and a real tap on a
menu item. A full-resolution screenshot alone cannot verify the buffer size.
