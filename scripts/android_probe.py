"""Package only the adapter in a local debug APK, isolated from installed launchers."""
import json
import os
from pathlib import Path
import subprocess
import sys
import zipfile

def run(*args):
    subprocess.run(args, check=True)

abi = "x86_64"
sdk = Path(os.environ["ANDROID_HOME"])
ndk = Path(os.environ.get("NDK_HOME", sdk / "ndk/27.0.12077973"))
tools = sdk / "build-tools/35.0.0"
jar = sdk / "platforms/android-35/android.jar"
qt = Path(os.getenv("LUNA_QT_ROOT", "third_party/qt/6.7.3")) / "android_x86_64/lib"
out = Path("android/build/probe")
src = Path("android/adapter/src/main")
out.mkdir(parents=True, exist_ok=True)
assets = src / "assets"
runtime = os.getenv("LUNA_ANDROID_RUNTIME_ASSET_ROOT")
if runtime:
    run(sys.executable, "scripts/verify_android_runtime.py", "--root", Path(runtime) / "runtime")
run("javac", "--release", "17", "-classpath", jar,
    "-d", out / "classes", *sorted((src / "java").rglob("*.java")))
run("jar", "cf", out / "adapter.jar", "-C", out / "classes", ".")
run(tools / "d8.bat", "--min-api", "26", "--lib", jar, "--output", out, out / "adapter.jar",
    qt.parent / "jar/Qt6Android.jar")
run(tools / "aapt2.exe", "compile", "--dir", src / "res", "-o", out / "res.zip")
apk = out / "unsigned.apk"
run(tools / "aapt2.exe", "link", "-I", jar, "--manifest", "android/probe/AndroidManifest.xml",
    "-o", apk, out / "res.zip")
libs = [Path("android/build") / abi / "libluna_android_bridge.so",
        ndk / "toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/x86_64-linux-android/libc++_shared.so",
        *(qt / f"libQt6{module}_{abi}.so" for module in ("Core", "Gui", "Widgets"))]
with zipfile.ZipFile(apk, "a", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as dest:
    dest.write(out / "classes.dex", "classes.dex")
    for lib in libs:
        dest.write(lib, f"lib/{abi}/{lib.name}")
    root = Path(runtime) if runtime else assets
    dest.write(root / "runtime/asset-manifest.json", "assets/runtime/asset-manifest.json")
    if runtime:
        manifest = json.loads((root / "runtime/asset-manifest.json").read_text(encoding="utf-8"))
        for relative in sorted({entry["path"] for entry in manifest["abis"][abi]["jre"]}):
            file = root / "runtime" / abi / relative
            dest.write(file, "assets/" + file.relative_to(root).as_posix())
run(tools / "zipalign.exe", "-f", "4", apk, out / "aligned.apk")
key = out / "debug.jks"
if not key.exists():
    run("keytool", "-genkeypair", "-keystore", key, "-storepass", "android", "-keypass", "android",
        "-alias", "probe", "-keyalg", "RSA", "-dname", "CN=Luna Adapter Probe", "-validity", "365")
signed = out / "LunaAdapterProbe.apk"
run(tools / "apksigner.bat", "sign", "--ks", key, "--ks-pass", "pass:android",
    "--out", signed, out / "aligned.apk")
run(tools / "apksigner.bat", "verify", signed)
print(signed)
