#!/usr/bin/env python3
"""Verify a copied Android runtime tree against its ABI manifest.

The importer produces metadata even in dry-run mode.  This verifier is the
gate used before a runtime tree is handed to Gradle: it checks every listed
file, size and SHA-256, rejects duplicate paths, and makes sure a JRE has the
native JLI entry points needed by the Android launcher shim.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import sys


ABIS = ("arm64-v8a", "armeabi-v7a", "x86_64")
REQUIRED_COMPONENTS = ("jre", "lwjgl", "sdl", "openal", "glue")


def digest(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def verify(root: Path, require_components: tuple[str, ...]) -> dict:
    manifest_path = root / "asset-manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("schema", 0) < 2:
        raise ValueError("runtime manifest schema 2 or newer is required")
    abis = manifest.get("abis")
    if not isinstance(abis, dict):
        raise ValueError("manifest has no ABI map")

    totals: dict[str, dict[str, int]] = {}
    errors: list[str] = []
    for abi in ABIS:
        selected = abis.get(abi)
        if not isinstance(selected, dict):
            errors.append(f"{abi}: missing ABI entry")
            continue
        totals[abi] = {}
        seen: set[str] = set()
        for component in require_components:
            entries = selected.get(component)
            if not isinstance(entries, list) or not entries:
                errors.append(f"{abi}: required component {component} is empty")
                continue
            totals[abi][component] = len(entries)
            for item in entries:
                if not isinstance(item, dict):
                    errors.append(f"{abi}/{component}: entry is not an object")
                    continue
                relative = item.get("path")
                if not isinstance(relative, str):
                    errors.append(f"{abi}/{component}: missing path")
                    continue
                posix = PurePosixPath(relative)
                if posix.is_absolute() or ".." in posix.parts:
                    errors.append(f"{abi}/{component}: unsafe path {relative}")
                    continue
                if relative in seen:
                    errors.append(f"{abi}: duplicate path {relative}")
                seen.add(relative)
                path = root / abi / Path(*posix.parts)
                if not path.is_file():
                    errors.append(f"{abi}/{component}: missing {relative}")
                    continue
                expected_size = item.get("size")
                if isinstance(expected_size, int) and path.stat().st_size != expected_size:
                    errors.append(f"{abi}/{component}: size mismatch {relative}")
                expected_hash = item.get("sha256", "").lower()
                if expected_hash and digest(path) != expected_hash:
                    errors.append(f"{abi}/{component}: sha256 mismatch {relative}")

        jre_paths = {item.get("path") for item in selected.get("jre", []) if isinstance(item, dict)}
        for required in ("release", "lib/libjli.so"):
            if required not in jre_paths:
                errors.append(f"{abi}/jre: missing required JRE file {required}")

    if errors:
        raise ValueError("\n".join(errors))
    return {"ok": True, "root": str(root), "abis": totals}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True, help="directory containing asset-manifest.json")
    parser.add_argument(
        "--require-components",
        default=",".join(REQUIRED_COMPONENTS),
        help="comma-separated component names that must be populated for every ABI",
    )
    args = parser.parse_args()
    try:
        result = verify(args.root.resolve(), tuple(x.strip() for x in args.require_components.split(",") if x.strip()))
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"Android runtime verification failed: {error}", file=sys.stderr)
        return 1
    print(json.dumps(result, ensure_ascii=False, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
