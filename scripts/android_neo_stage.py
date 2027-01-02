"""Overlay the generated Tauri v2 project with the private Qt service and its ABI libraries."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

project = Path("neo-ui/src-tauri/gen/android")
app = project / "app"
src = app / "src/main"
abi = sys.argv[1]
qt = Path(os.environ["LUNA_QT_ROOT"]) / {"x86_64": "android_x86_64", "arm64-v8a": "android_arm64_v8a"}[abi]
ndk = Path(os.environ["NDK_HOME"])
triple = {"x86_64": "x86_64-linux-android", "arm64-v8a": "aarch64-linux-android"}[abi]
backend = Path(sys.argv[2]) / f"libLunaBackend_{abi}.so"


def replace(path, before, after):
    text = path.read_text(encoding="utf-8")
    if after in text:
        return
    if before not in text:
        sys.exit(f"Unexpected Tauri template in {path}: {before}")
    path.write_text(text.replace(before, after, 1), encoding="utf-8")


for script in (project / "build.gradle.kts", project / "buildSrc/build.gradle.kts"):
    replace(script, "gradle:9.5.2", "gradle:9.5.3")
# Cargo plugins can be on another Windows volume. Kotlin incremental caches
# cannot relativize their absolute source paths against the Gradle root.
props = project / "gradle.properties"
if "kotlin.incremental=false" not in props.read_text():
    with props.open("a", encoding="utf-8") as out:
        out.write("\nkotlin.incremental=false\norg.gradle.workers.max=3\n")
gradle = app / "build.gradle.kts"
for field in ("compileSdk", "targetSdk"):
    replace(gradle, field + " = 37", field + " = 36")
# Qt must not leak from a previous build for a different ABI.
if "packaging.jniLibs.useLegacyPackaging" not in gradle.read_text(encoding="utf-8"):
    replace(gradle, "    defaultConfig {", """    packaging.jniLibs.useLegacyPackaging = true
    sourceSets["main"].jniLibs.srcDir("qtLibs")
    defaultConfig {""")
for previous in ("qtLibs", "qtNative/x86_64", "qtNative/arm64-v8a"):
    old = f'jniLibs.srcDir("{previous}")'
    if old in gradle.read_text(encoding="utf-8"):
        replace(gradle, old, f'jniLibs.srcDir("qtNative/{abi}")')
        break
else:
    sys.exit("Missing Qt JNI source directory in Gradle template")
for dependency in ('"org.tukaani:xz:1.10"', '"org.apache.commons:commons-compress:1.28.0"',
                   'fileTree("qtJars") { include("*.jar") }'):
    if f"implementation({dependency})" not in gradle.read_text(encoding="utf-8"):
        replace(gradle, "dependencies {", "dependencies {\n    implementation(" + dependency + ")")
replace(src / "AndroidManifest.xml", "    <application", """    <uses-permission android:name="android.permission.ACCESS_NETWORK_STATE" />
    <application""")
if 'android:name=".LauncherService"' not in (src / 'AndroidManifest.xml').read_text():
    replace(src / "AndroidManifest.xml", "        <activity", """        <service android:name=".LauncherService"
            android:process=":launcher" android:exported="false">
            <meta-data android:name="android.app.lib_name" android:value="LunaBackend" />
            <meta-data android:name="android.app.arguments" android:value="--mcp" />
            <meta-data android:name="android.app.background_running" android:value="true" />
        </service>
        <activity""")
tests = app / "src/test/java/org/lunalauncher/neo"
tests.mkdir(parents=True, exist_ok=True)
shutil.copyfile("android/neo/test/LoaderLaunchTest.kt", tests / "LoaderLaunchTest.kt")
for name in ("JavaRuntimes.java", "RuntimeManager.java", "RuntimeProbe.java"):
    shutil.copyfile(Path("android/neo") / name, src / "java/org/lunalauncher/neo" / name)
(src / "assets").mkdir(exist_ok=True)
shutil.copyfile("android/neo/java-runtimes.json", src / "assets/java-runtimes.json")
if 'android:name=".RuntimeManager"' not in (src / 'AndroidManifest.xml').read_text():
    replace(src / 'AndroidManifest.xml', '        <activity', '''        <activity android:name=".RuntimeManager" android:exported="false" android:configChanges="orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode" />
        <activity android:name=".RuntimeProbe" android:configChanges="orientation|keyboardHidden|screenSize|smallestScreenSize|screenLayout|uiMode" android:process=":jreprobe" android:exported="false" />
        <activity''')
shutil.copyfile("android/neo/MainActivity.kt", src / "java/org/lunalauncher/neo/MainActivity.kt")
if 'android:name=".RemoteHostService"' not in (src / 'AndroidManifest.xml').read_text():
    replace(src / 'AndroidManifest.xml', '        <activity', '''        <service android:name=".RemoteHostService" android:exported="false" />
        <activity''')
# The embedded Java 8/21 Android runtimes do not preserve Android heap tags.
replace(src / "AndroidManifest.xml", '    <application', '    <application android:allowNativeHeapPointerTagging="false"')
# Reopening the launcher icon must not clear an active game above it.
replace(src / "AndroidManifest.xml", 'android:launchMode="singleTask"', 'android:launchMode="singleTop"')
if 'android:name=".GameActivity"' not in (src / 'AndroidManifest.xml').read_text():
    replace(src / 'AndroidManifest.xml', '        <activity', """        <activity android:name=".GameActivity" android:exported="false" android:process=":game"
            android:screenOrientation="sensorLandscape" android:configChanges="orientation|screenSize|keyboardHidden|screenLayout|smallestScreenSize" />
        <activity""")
# The WebView overlay shares a process with HotSpot. HWUI worker threads can
# access destroyed mutexes during System.exit. The SurfaceView renders independently.
replace(src / 'AndroidManifest.xml', 'android:process=":game"', 'android:process=":game" android:theme="@style/LunaGame"')
replace(src / 'AndroidManifest.xml', 'android:theme="@style/LunaGame"', 'android:theme="@style/LunaGame" android:hardwareAccelerated="false"')
for qualifier, parent, items in [
    ('values', 'Theme.luna_neo_ui', ''),
    ('values-sw600dp-v27', 'android:style/Theme.Material.NoActionBar', """
        <item name="android:windowIsFloating">true</item>
        <item name="android:windowIsTranslucent">true</item>
        <item name="android:windowBackground">@android:color/transparent</item>
        <item name="android:backgroundDimEnabled">false</item>
        <item name="android:windowDisablePreview">true</item>"""),
]:
    folder = src / 'res' / qualifier
    folder.mkdir(exist_ok=True)
    (folder/'luna_game.xml').write_text(f'<resources><style name="LunaGame" parent="{parent}">{items}</style></resources>')

# Stage the host-side SDL Java bindings from the same FCL checkout as SDL-release.
bindings = Path(os.environ['LUNA_FCL_ROOT']) / 'FCL/src/main/java/org/libsdl/app'
dest = src/'java/org/libsdl/app'
dest.mkdir(parents=True, exist_ok=True)
for source in bindings.glob('*.java'):
    code = source.read_text(encoding='utf-8')
    code = code.replace('com.tungsten.fcl.game.sdl.SdlBridge', 'org.lunalauncher.neo.SdlBridge')
    code = code.replace('import com.tungsten.fcl.control.keyboard.TouchCharInput;', '').replace('TouchCharInput.disableActiveInput();', '')
    code = code.replace('import com.tungsten.fclauncher.bridge.FCLBridge;', '').replace('FCLBridge.openLink(url);\n        return true;', 'return false;')
    code = code.replace('androidx.appcompat.app.AlertDialog', 'android.app.AlertDialog')
    code = code.replace('import com.google.android.material.button.MaterialButton;', 'import android.widget.Button;')
    code = code.replace('import com.google.android.material.dialog.MaterialAlertDialogBuilder;', '')
    code = code.replace('MaterialAlertDialogBuilder', 'AlertDialog.Builder').replace('MaterialButton', 'Button')
    (dest/source.name).write_text(code, encoding='utf-8')
for name in ('LoaderLaunch.kt','GameActivity.kt','GameDisplay.kt','GameWindow.kt','RemoteSession.kt','GameRemote.kt','SdlBridge.kt','GameDevices.kt','CallbackBridge.java','LunaActivity.java','JREUtils.java'):
    shutil.copy2(Path('android/neo') / name,src/'java/org/lunalauncher/neo')
jars = app / "qtJars"
jars.mkdir(exist_ok=True)
for name in ("Qt6Android", "Qt6AndroidMultimedia", "Qt6AndroidNetwork", "Qt6AndroidNetworkInformationBackend"):
    shutil.copy2(qt / f"jar/{name}.jar", jars)
# Keep Qt out of Tauri's generated jniLibs path, which its CLI cleans on each build.
native = app / "qtNative" / abi / abi
native.mkdir(parents=True, exist_ok=True)
libcxx = ndk / "toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib" / triple / "libc++_shared.so"
shutil.copy2(libcxx, native)
modules = ["Core", "Concurrent", "Gui", "Network", "Multimedia", "NetworkAuth", "OpenGL", "Svg", "WebSockets", "Widgets", "Xml"]
libraries = ["c++_shared", "crypto_3", "ssl_3"]
for name in libraries[1:]:
    shutil.copy2(Path("android/build/tls") / abi / f"lib{name}.so", native)
assets = src / "assets"
assets.mkdir(exist_ok=True)
shutil.copy2("android/neo/controls.html", assets)
shutil.copy2("android/build/openssl-3.5.10/LICENSE.txt", assets / "OpenSSL-LICENSE.txt")
for module in modules:
    name = f"Qt6{module}_{abi}"
    shutil.copy2(qt / f"lib/lib{name}.so", native)
    libraries.append(name)
for kind in ("platforms", "imageformats", "iconengines", "tls", "networkinformation"):
    for plugin in (qt / "plugins" / kind).glob(f"*_{abi}.so"):
        shutil.copy2(plugin, native)
items = "".join(f"\n        <item>{abi};{name}</item>" for name in libraries)
(src / "res/values/qt_libs.xml").write_text(f"""<resources>
    <array name="bundled_libs" />
    <array name="qt_libs">{items}
    </array>
    <array name="load_local_libs">
        <item>{abi};libplugins_platforms_qtforandroid_{abi}.so</item>
    </array>
    <string name="static_init_classes"></string>
    <string name="use_local_qt_libs">1</string>
    <string name="bundle_local_qt_libs">1</string>
    <string name="system_libs_prefix"></string>
</resources>
""", encoding="utf-8")
strip = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe"
subprocess.run([strip, "--strip-debug", "-o", native / backend.name, backend], check=True)

subprocess.run([sys.executable, "scripts/android_game.py", abi], check=True)
