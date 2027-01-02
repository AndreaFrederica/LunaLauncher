"""Pixi entry point for the Luna 12 Qt service and Tauri Android debug package."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
from zipfile import ZipFile

root = Path.cwd()
phase, abi = sys.argv[1:]
target, kit = {"x86_64": ("x86_64", "android_x86_64"), "arm64-v8a": ("aarch64", "android_arm64_v8a")}[abi]
build = Path("build-android-x86" if target == "x86_64" else "build-android-arm64")
neo = root / "neo-ui"
qt = Path(os.getenv("LUNA_QT_ROOT", "third_party/qt/6.7.3")).resolve()
host = Path(os.environ.get("QT_HOST_PATH", qt / "msvc2019_64"))
sdk = Path(os.environ["ANDROID_HOME"])
ndk = Path(os.environ.get("NDK_HOME", sdk / "ndk/27.0.12077973"))
os.environ.update(LUNA_QT_ROOT=str(qt), ANDROID_SDK_ROOT=str(sdk), NDK_HOME=str(ndk), ANDROID_NDK_ROOT=str(ndk))


def run(*args, cwd=root):
    subprocess.run(args, check=True, cwd=cwd)


offline_test = phase == "offline-test"
if phase not in ("backend", "apk", "offline-test"):
    sys.exit(f"Unknown phase: {phase}")


def build_backend():
    for project, folder in (("libarchive", "libarchive-3.8.7"), ("qrencode", "libqrencode-4.1.1")):
        if not (root / "subprojects" / folder / "CMakeLists.txt").exists():
            run("meson", "subprojects", "download", project)
    if "ECM_DIR" not in os.environ:
        ecm = root / "android/build/ecm"
        run("cmake", "-G", "Ninja", "-S", "libraries/extra-cmake-modules", "-B", ecm,
            "-DBUILD_TESTING=OFF", f"-DCMAKE_INSTALL_PREFIX={ecm.as_posix()}/install")
        run("cmake", "--install", ecm)
        os.environ["ECM_DIR"] = str(next((ecm / "install").rglob("ECMConfig.cmake")).parent)
    run("cmake", "-G", "Ninja", "-B", build, "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_TOOLCHAIN_FILE={qt.as_posix()}/{kit}/lib/cmake/Qt6/qt.toolchain.cmake",
        f"-DQT_HOST_PATH={host.as_posix()}", f"-DECM_DIR={Path(os.environ['ECM_DIR']).as_posix()}",
        f"-DANDROID_SDK_ROOT={sdk.as_posix()}", f"-DANDROID_NDK_ROOT={ndk.as_posix()}",
        f"-DANDROID_ABI={abi}", "-DANDROID_PLATFORM=android-26", "-DANDROID_STL=c++_shared",
        "-DLauncher_ENABLE_LUNA_DOWNLOAD=ON", "-DLauncher_ENABLE_JAVA_DOWNLOADER=OFF", "-DLauncher_BUILD_YGGDRASIL=OFF",
        f"-DLUNA_ANDROID_DEVELOPER_BUILD={'ON' if offline_test else 'OFF'}",
        "-DLauncher_BUNDLE_ARIA2C=OFF", "-DBUILD_TESTING=OFF")
    run("cmake", "--build", build, "--target", "LunaBackend", "--parallel", os.getenv("LUNA_ANDROID_JOBS", "6"))


build_backend()
if phase != "backend":
    if not (root / "android/build/tls" / abi / "libssl_3.so").exists() or not (
        root / "android/build/tls" / abi / "libcrypto_3.so"
    ).exists():
        run(os.getenv("MSYS_BASH", "C:/msys64/usr/bin/bash.exe"), "scripts/android_tls.sh", abi)
    # Pixi's desktop compiler has no Android std. Use the installed rustup target.
    rustc = Path(subprocess.check_output(["rustup", "which", "rustc"], text=True).strip())
    os.environ["RUSTC"] = str(rustc)
    os.environ["PATH"] = str(rustc.parent) + os.pathsep + os.environ["PATH"]
    os.environ.setdefault("CARGO_PROFILE_DEV_DEBUG", "0")
    os.environ.setdefault("CARGO_BUILD_JOBS", "3")
    cli_dir = root / "android/build/cli"
    cli_dir.mkdir(parents=True, exist_ok=True)
    cli = cli_dir / "node_modules/.bin/tauri.cmd"
    if not cli.exists():
        run(shutil.which("pnpm"), "--dir", cli_dir, "add", "@tauri-apps/cli@2.13.1")
    if not (neo / "src-tauri/gen/android/gradlew.bat").exists():
        run(cli, "android", "init", "--ci", "--skip-targets-install", cwd=neo)
    run(sys.executable, "scripts/android_neo_stage.py", abi, build)
    run(sys.executable, "scripts/android_luna_download.py", abi, neo / "src-tauri/gen/android/app/qtNative" / abi / abi)
    run(sys.executable, "scripts/android_yggdrasil.py", abi, neo / "src-tauri/gen/android/app/qtNative" / abi / abi)
    run(cli, "android", "build", "--debug", "--apk", "--target", target, cwd=neo)
    apk = neo / "src-tauri/gen/android/app/build/outputs/apk/universal/debug/app-universal-debug.apk"
    with ZipFile(apk) as package:
        names = set(package.namelist())
        targets = {entry.split("/")[1] for entry in names if entry.startswith("lib/")}
        if targets != {abi}:
            sys.exit(f"Unexpected APK architectures: {targets}")
        for library in ("libluna_yggdrasil.so", "libLuna.Download.so", "libcrypto_3.so", "libssl_3.so", "libluna_neo_ui_lib.so", f"libLunaBackend_{abi}.so", f"libplugins_platforms_qtforandroid_{abi}.so"):
            if f"lib/{abi}/{library}" not in names:
                sys.exit(f"APK missing {library}")
    run(sys.executable, "scripts/verify_android_game.py", apk, abi)
    variant = "offline-test" if offline_test else "debug"
    output = root / "android/build" / f"LunaNeo-{abi}-{variant}.apk"
    shutil.copy2(apk, output)
    print(output)
