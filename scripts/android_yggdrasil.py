# SPDX-License-Identifier: GPL-3.0-only
"""Build the managed authentication sidecar as a package-manager installed Android PIE."""
import os
from pathlib import Path
import subprocess
import sys


def build(abi, destination):
    arch = {"x86_64": "x86_64", "arm64-v8a": "aarch64"}[abi]
    target = arch + "-linux-android"
    tools = Path(os.environ["NDK_HOME"]) / "toolchains/llvm/prebuilt/windows-x86_64/bin"
    linker = tools / (target + "26-clang.cmd")
    env = os.environ.copy()
    env["PATH"] = str(tools) + os.pathsep + env["PATH"]
    key = target.replace("-", "_")
    env["CARGO_TARGET_" + key.upper() + "_LINKER"] = str(linker)
    env["CC_" + key] = str(linker)
    env["AR_" + key] = str(tools / "llvm-ar.exe")
    env["CARGO_PROFILE_DEV_DEBUG"] = "0"
    env["RUSTFLAGS"] = "-Clink-arg=-Wl,-z,max-page-size=16384"
    project = Path(__file__).resolve().parents[1] / "yggdrasil"
    out = project / "target"
    subprocess.run(["cargo", "build", "--locked", "--target", target, "--target-dir", out,
                    "--bin", "yggdrasil-server"], cwd=project, env=env, check=True)
    destination.mkdir(parents=True, exist_ok=True)
    subprocess.run([tools / "llvm-strip.exe", "--strip-unneeded", out / target / "debug/yggdrasil-server",
                    "-o", destination / "libluna_yggdrasil.so"], check=True)


if __name__ == "__main__":
    build(sys.argv[1], Path(sys.argv[2]))
