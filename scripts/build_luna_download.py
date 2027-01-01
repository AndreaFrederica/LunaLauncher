#!/usr/bin/env python3
"""Build Luna.Download via .NET NativeAOT with optional content-addressed caching."""

import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path


EXCLUDED_DIRS = {"bin", "obj", "publish-aot"}


def compute_source_hash(
    source_root: Path,
    dotnet: str,
    config: str,
    rid: str,
    target_name: str,
) -> str:
    hasher = hashlib.sha256()
    version = subprocess.run(
        [dotnet, "--version"],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    for token in (version, config, rid, target_name):
        hasher.update(token.encode("utf-8"))
        hasher.update(b"\0")

    for dirpath, dirnames, filenames in os.walk(source_root):
        dirnames[:] = sorted(d for d in dirnames if d not in EXCLUDED_DIRS)
        for filename in sorted(filenames):
            if not filename.endswith((".cs", ".csproj")):
                continue
            file_path = Path(dirpath) / filename
            rel = file_path.relative_to(source_root).as_posix()
            hasher.update(rel.encode("utf-8"))
            hasher.update(b"\0")
            hasher.update(file_path.read_bytes())
            hasher.update(b"\0")

    return hasher.hexdigest()


def main() -> None:
    if len(sys.argv) != 7:
        raise SystemExit(
            "Usage: build_luna_download.py <dotnet> <source_root> <config> <rid> <target_name> <output_file>"
        )

    dotnet, source_root_arg, config, rid, target_name, output_file_arg = sys.argv[1:]
    source_root = Path(source_root_arg).resolve()
    output_file = Path(output_file_arg).resolve()
    output_dir = output_file.parent
    output_dir.mkdir(parents=True, exist_ok=True)

    cache_root_env = os.environ.get("LUNA_DOTNET_CACHE_DIR", "").strip()
    cache_file: Path | None = None
    cache_root: Path | None = None
    if cache_root_env:
        cache_root = Path(cache_root_env).resolve()
        digest = compute_source_hash(source_root, dotnet, config, rid, target_name)
        cache_file = cache_root / digest / output_file.name
        if cache_file.is_file():
            print(f"[Luna.Download] Cache hit ({digest[:12]}): {cache_file}", flush=True)
            shutil.copy2(cache_file, output_file)
            return

    subprocess.run(
        [
            dotnet,
            "publish",
            str(source_root / "Luna.Download.csproj"),
            "-c",
            config,
            "-r",
            rid,
            "--self-contained",
            "true",
            f"-p:LunaNativeName={target_name}",
            "-o",
            str(output_dir),
            "--nologo",
            "-v",
            "quiet",
        ],
        check=True,
    )

    if not output_file.is_file():
        raise SystemExit(f"Expected Luna.Download output not found: {output_file}")

    if cache_file is not None and cache_root is not None:
        if cache_root.is_dir():
            for child in cache_root.iterdir():
                if child != cache_file.parent:
                    if child.is_dir():
                        shutil.rmtree(child, ignore_errors=True)
                    else:
                        child.unlink(missing_ok=True)
        cache_file.parent.mkdir(parents=True, exist_ok=True)
        tmp_path = cache_file.with_suffix(cache_file.suffix + ".tmp")
        shutil.copy2(output_file, tmp_path)
        tmp_path.replace(cache_file)
        print(f"[Luna.Download] Cached NativeAOT output: {cache_file}", flush=True)


if __name__ == "__main__":
    main()
