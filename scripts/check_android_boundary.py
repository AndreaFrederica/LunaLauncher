#!/usr/bin/env python3
"""Check that Android platform dependencies stay behind the adapter boundary.

The shared launcher may select an Android implementation through its build
files and platform-neutral contracts, but it must not include Android SDK/JNI
headers or refer to Android host classes directly.  This check intentionally
does not ban ``Q_OS_ANDROID``: capability selection belongs in shared
platform-neutral code, while the Android implementation belongs under
``android/adapter``.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import sys


TEXT_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".java", ".kt"}

# These are Android implementation details.  A shared source can mention
# Q_OS_ANDROID and Launcher_IS_ANDROID to select a platform implementation,
# but it must not pull in the Android ABI or host classes itself.
FORBIDDEN_IN_SHARED = (
    "#include <android/",
    '#include "android/',
    "#include <jni.h>",
    "#include \"jni.h\"",
    "JNIEnv",
    "ANativeWindow",
    "__android_log_",
    "android.view.",
    "android.os.",
    "org.qtproject.qt.android",
    "LunaActivity",
    "LunaQtActivity",
)


def scan(root: Path) -> list[str]:
    launcher = root / "launcher"
    violations: list[str] = []
    for path in sorted(launcher.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in TEXT_EXTENSIONS:
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        for line_number, line in enumerate(text.splitlines(), 1):
            if any(token in line for token in FORBIDDEN_IN_SHARED):
                relative = path.relative_to(root).as_posix()
                violations.append(f"{relative}:{line_number}: {line.strip()}")
    return violations


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    violations = scan(args.root.resolve())
    if violations:
        print("Android boundary violation(s) found in shared launcher sources:", file=sys.stderr)
        print("\n".join(violations), file=sys.stderr)
        return 1
    print("Android boundary check passed: launcher/ contains no Android SDK/JNI host dependency.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
