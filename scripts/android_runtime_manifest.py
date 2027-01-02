#!/usr/bin/env python3
"""Generate a reproducible Android runtime asset manifest.

This tool only uses the Python standard library and is intended to run through
the repository's Pixi environment.  It understands the AAR/component layout
used by Amethyst-Android and converts it into the ABI-scoped asset contract
consumed by android/adapter/RuntimeAssets.java.

By default the command is a dry run: it writes a manifest but does not copy
third-party payloads.  Pass --copy explicitly when the source and licenses
have been reviewed and the generated files should be staged into the APK.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import tempfile
import zipfile
from pathlib import Path, PurePosixPath


ABIS = ("arm64-v8a", "armeabi-v7a", "x86_64")
ABI_ALIASES = {"x86": "x86_64"}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def safe_relative(value: str) -> str:
    path = PurePosixPath(value)
    if path.is_absolute() or ".." in path.parts:
        raise ValueError(f"unsafe asset path: {value}")
    return path.as_posix()


def add_entry(entries: dict[str, list[dict]], component: str, path: Path, relative: str, source: str, license_name: str | None = None) -> None:
    relative = safe_relative(relative)
    entry = {
        "path": relative,
        "sha256": sha256(path),
        "size": path.stat().st_size,
        "source": source,
    }
    if license_name:
        entry["license"] = license_name
    if entries.get(component) is None:
        entries[component] = []
    entries.setdefault(component, []).append(entry)


def copy_entry(source: Path, root: Path, relative: str, copy_files: bool) -> Path:
    destination = root / relative
    if copy_files:
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
    return destination


def extract_entry(archive: zipfile.ZipFile, member: str, root: Path, relative: str, copy_files: bool) -> tuple[str, int, Path | None]:
    destination = root / relative
    if copy_files:
        destination.parent.mkdir(parents=True, exist_ok=True)
        with archive.open(member) as source, destination.open("wb") as target:
            shutil.copyfileobj(source, target, length=1024 * 1024)
    # Hashing an archive member without extracting it keeps dry-run mode cheap.
    if not copy_files:
        with archive.open(member) as source:
            digest = hashlib.sha256()
            size = 0
            for block in iter(lambda: source.read(1024 * 1024), b""):
                size += len(block)
                digest.update(block)
        return digest.hexdigest(), size, None
    return sha256(destination), destination.stat().st_size, destination


def add_archive_entry(entries: dict[str, list[dict]], component: str, archive: zipfile.ZipFile, member: str, destination_root: Path, relative: str, source: str, license_name: str | None, copy_files: bool) -> None:
    if copy_files:
        digest, size, _ = extract_entry(archive, member, destination_root, relative, True)
    else:
        digest, size, _ = extract_entry(archive, member, destination_root, relative, False)
    entry = {"path": relative, "sha256": digest, "size": size, "source": source}
    if license_name:
        entry["license"] = license_name
    entries.setdefault(component, []).append(entry)


def parse_jre_specs(values: list[str]) -> dict[str, Path]:
    """Parse repeated ``ABI=path`` JRE roots with an explicit ABI contract."""
    result: dict[str, Path] = {}
    for value in values:
        if "=" not in value:
            raise SystemExit(f"JRE root must use ABI=path syntax: {value}")
        abi, raw_path = value.split("=", 1)
        abi = ABI_ALIASES.get(abi.strip(), abi.strip())
        if abi not in ABIS:
            raise SystemExit(f"unsupported JRE ABI: {abi}")
        path = Path(raw_path).expanduser().resolve()
        if not path.is_dir():
            raise SystemExit(f"JRE root is not a directory: {path}")
        if abi in result:
            raise SystemExit(f"duplicate JRE ABI: {abi}")
        result[abi] = path
    return result


def add_jre_root(entries: dict[str, list[dict]], abi: str, root: Path, output_root: Path, copy_files: bool) -> None:
    """Add a complete extracted JRE while flattening symlinks into APK files.

    Android assets cannot carry the POSIX symlink graph from a tarball.  The
    extracted target bytes are copied as ordinary files, and the manifest keeps
    the original relative layout so ``libjli.so`` remains at a normal JRE path.
    """
    for source in sorted(root.rglob("*")):
        if not source.is_file():
            continue
        relative = safe_relative(source.relative_to(root).as_posix())
        destination = output_root / abi / relative
        if copy_files:
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, destination, follow_symlinks=True)
        add_entry(
            entries,
            "jre",
            source,
            relative,
            f"jre:{root}:{relative}",
            "OpenJDK GPLv2 with Classpath Exception",
        )


def build_manifest(source_root: Path, output_root: Path, copy_files: bool, jre_roots: dict[str, Path] | None = None) -> dict:
    app = source_root / "app_pojavlauncher"
    libs = app / "libs"
    component_root = app / "src" / "main" / "assets" / "components"
    if not libs.is_dir() or not component_root.is_dir():
        raise SystemExit(f"Amethyst app layout not found below {source_root}")

    if copy_files:
        output_root.mkdir(parents=True, exist_ok=True)
        for child in output_root.iterdir():
            if child.name == "asset-manifest.json":
                continue
            if child.is_dir():
                shutil.rmtree(child)
            else:
                child.unlink()

    per_abi: dict[str, dict[str, list[dict] | None]] = {
        abi: {"jre": None, "lwjgl": [], "jna": [], "sdl": [], "openal": [], "glue": []}
        for abi in ABIS
    }
    licenses: list[dict] = []

    aar_component = {
        "SDL-release.aar": "sdl",
        "openal-soft-release.aar": "openal",
        "MobileGlues-release.aar": "glue",
        "angle-release.aar": "glue",
        "kopper-zink-release.aar": "glue",
        "spirv-cross-natives.aar": "glue",
        "zstd-jni-release.aar": "glue",
        "SimpleFPEWrapper-release.aar": "glue",
    }
    for archive_path in sorted(libs.glob("*.aar")):
        component = aar_component.get(archive_path.name)
        if component is None and archive_path.name.startswith("lwjgl-") and "-natives-" in archive_path.name:
            component = "lwjgl"
        if component is None:
            continue
        with zipfile.ZipFile(archive_path) as archive:
            members = archive.namelist()
            for member in members:
                if member.startswith("assets/licenses/") and not member.endswith("/"):
                    name = Path(member).name
                    if copy_files:
                        destination = output_root / "licenses" / name
                        destination.parent.mkdir(parents=True, exist_ok=True)
                        with archive.open(member) as source, destination.open("wb") as target:
                            shutil.copyfileobj(source, target, length=1024 * 1024)
                        digest = sha256(destination)
                        size = destination.stat().st_size
                    else:
                        digest, size, _ = extract_entry(archive, member, output_root, f"licenses/{name}", False)
                    licenses.append({"path": f"licenses/{name}", "sha256": digest, "size": size, "source": f"{archive_path.name}:{member}"})
            for abi in ABIS:
                source_abi = abi
                prefix = f"jni/{source_abi}/"
                if not any(member.startswith(prefix) for member in members) and abi == "x86_64":
                    source_abi = "x86"
                    prefix = f"jni/{source_abi}/"
                for member in members:
                    if member.startswith(prefix) and not member.endswith("/"):
                        relative = f"{component}/{archive_path.stem}/{abi}/{Path(member).name}"
                        license_name = next((item["path"] for item in licenses if item["source"].startswith(f"{archive_path.name}:")), None)
                        add_archive_entry(per_abi[abi], component, archive, member, output_root / abi, relative, f"{archive_path.name}:{member}", license_name, copy_files)
                    if component == "lwjgl" and member.startswith("assets/components/") and not member.endswith("/"):
                        parts = PurePosixPath(member).parts
                        if len(parts) < 5 or parts[2] == "":
                            continue
                        version = parts[2].removesuffix("-natives")
                        if abi not in member:
                            continue
                        relative = f"lwjgl/{version}/native/{abi}/{Path(member).name}"
                        add_archive_entry(
                            per_abi[abi], component, archive, member, output_root / abi, relative, f"{archive_path.name}:{member}", None, copy_files
                        )

    # The Java-side LWJGL jars and Amethyst's Android Java compatibility jars
    # are ABI-independent, but the runtime contract remains ABI-scoped so a
    # selected ABI can be staged into one private directory atomically.
    for source in sorted(component_root.rglob("*")):
        if not source.is_file() or source.name == "version":
            continue
        relative_source = source.relative_to(component_root).as_posix()
        if relative_source.startswith("lwjgl3/"):
            component = "lwjgl"
            relative = f"lwjgl/java/{relative_source.removeprefix('lwjgl3/')}"
        elif relative_source.startswith(("caciocavallo/", "caciocavallo17/")):
            component = "jre"
            relative = f"jre/{relative_source}"
        else:
            component = "jre"
            relative = f"jre/{relative_source}"
        for abi in ABIS:
            destination = copy_entry(source, output_root / abi, relative, copy_files)
            add_entry(per_abi[abi], component, source, relative, f"components/{relative_source}")

    for abi, root in (jre_roots or {}).items():
        add_jre_root(per_abi[abi], abi, root, output_root, copy_files)

    return {
        "schema": 2,
        "description": "ABI-scoped runtime payloads imported from Amethyst-Android; every file is SHA-256 verified before staging.",
        "source": {"project": "Amethyst-Android", "root": str(source_root), "tool": "scripts/android_runtime_manifest.py"},
        "licenses": licenses,
        "abis": per_abi,
        "notes": (
            "JRE entries are present for the explicitly supplied ABI roots; every JRE file is flattened and SHA-256 verified."
            if any(jre_roots or {})
            else "JRE itself is intentionally null until a redistributable OpenJDK build and license metadata are supplied."
        ),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True, help="Amethyst-Android checkout")
    parser.add_argument("--output", type=Path, required=True, help="runtime/asset-manifest.json")
    parser.add_argument("--copy", action="store_true", help="copy payloads into runtime/<abi> before writing the manifest")
    parser.add_argument(
        "--jre-root",
        action="append",
        default=[],
        metavar="ABI=PATH",
        help="add an extracted Android JRE root for one ABI; repeat for multiple ABIs",
    )
    args = parser.parse_args()

    manifest = build_manifest(
        args.source.resolve(),
        args.output.resolve().parent,
        args.copy,
        parse_jre_specs(args.jre_root),
    )
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    counts = {
        abi: {component: len(value or []) for component, value in data.items()}
        for abi, data in manifest["abis"].items()
    }
    print(json.dumps({"manifest": str(args.output), "copied": args.copy, "entries": counts}, ensure_ascii=False))


if __name__ == "__main__":
    main()
