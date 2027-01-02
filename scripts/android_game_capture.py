# SPDX-License-Identifier: MPL-2.0
"""Capture a bounded sequence for visual review during a physical Luna game run."""
import argparse
import re
import struct
import subprocess
import time
from datetime import datetime
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("serial", help="USB device serial from adb devices")
    parser.add_argument("--adb", default="adb")
    parser.add_argument("--count", type=int, choices=range(1, 31), default=6)
    parser.add_argument("--interval", type=float, default=10)
    parser.add_argument("--output", type=Path, default=Path("android/build/captures"))
    args = parser.parse_args()
    if not 0 <= args.interval <= 120:
        parser.error("interval must be between 0 and 120 seconds")

    def adb(*command):
        return subprocess.check_output([args.adb, "-s", args.serial, *command], timeout=20)

    if args.serial.startswith("emulator-") or adb("shell", "getprop ro.kernel.qemu").strip() == b"1":
        parser.error("select a physical device")

    def focused():
        focus = adb("shell", "dumpsys window | grep mCurrentFocus")
        return re.search(rb" org[.]lunalauncher[.]neo/(?:org[.]lunalauncher[.]neo)?[.]GameActivity[} ]", focus)

    output = args.output / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    for i in range(args.count):
        if i:
            time.sleep(args.interval)
        if not focused():
            raise SystemExit("Capture stopped: Luna game is not focused")
        frame = adb("exec-out", "screencap", "-p")
        if not focused():
            raise SystemExit("Focus changed during capture, frame discarded")
        if not frame.startswith(bytes.fromhex("89504e470d0a1a0a")) or not frame.endswith(bytes.fromhex("49454e44ae426082")):
            raise SystemExit("Incomplete PNG from adb")
        width, height = struct.unpack(">II", frame[16:24])
        output.mkdir(parents=True, exist_ok=True)
        file = output / f"{i:02}-{width}x{height}.png"
        file.write_bytes(frame)
        print(file, flush=True)


if __name__ == "__main__":
    main()
