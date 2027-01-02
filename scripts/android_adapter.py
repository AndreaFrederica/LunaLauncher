"""Build the Luna 11 adapter against Luna 12 headers without building the desktop UI."""
import os
from pathlib import Path
import subprocess
import sys

abi = sys.argv[1]
kits = {"x86_64": "android_x86_64", "arm64-v8a": "android_arm64_v8a", "armeabi-v7a": "android_armv7"}
qt = Path(os.getenv("LUNA_QT_ROOT", "third_party/qt/6.7.3")).resolve()
sdk = Path(os.environ["ANDROID_HOME"])
ndk = Path(os.environ.get("NDK_HOME", sdk / "ndk/27.0.12077973"))
host = Path(os.environ.get("QT_HOST_PATH", qt / "msvc2019_64"))
build = Path("android/build") / abi
toolchain = qt / kits[abi] / "lib/cmake/Qt6/qt.toolchain.cmake"
for path in (toolchain, sdk, ndk, host):
    if not path.exists():
        sys.exit(f"Missing Android build dependency: {path}")
subprocess.run(["cmake", "-S", "android", "-B", build, "-G", "Ninja",
                f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}", f"-DQT_HOST_PATH={host.as_posix()}",
                f"-DANDROID_SDK_ROOT={sdk.as_posix()}", f"-DANDROID_NDK_ROOT={ndk.as_posix()}",
                f"-DANDROID_ABI={abi}", "-DANDROID_PLATFORM=android-26",
                "-DANDROID_STL=c++_shared", "-DCMAKE_BUILD_TYPE=Release"], check=True)
subprocess.run(["cmake", "--build", build, "--target", "luna_android_bridge"], check=True)
