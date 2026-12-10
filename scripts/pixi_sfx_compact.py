#!/usr/bin/env python3
"""Build the Windows Setup with a solid 7z payload and full CJK fonts."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from urllib.request import urlopen

from pixi_sfx import sha256
from windows_update_manifest import read_launcher_version, write_manifest


ROOT = Path(__file__).resolve().parent.parent
SOURCE_HAN = "https://raw.githubusercontent.com/adobe-fonts/source-han-sans/2.005R"
PLAN_REPO = "https://github.com/Fitzgerald-Porthmouth-Koenigsegg/Plangothic_Project"
PLAN_TAG = "V2.9.5795"
FONT_FILES = {
    "SourceHanSansSC-Regular.otf": (
        f"{SOURCE_HAN}/OTF/SimplifiedChinese/SourceHanSansSC-Regular.otf",
        "f1d8611151880c6c336aabeac4640ef434fa13cbfbf1ffe82d0a71b2a5637256",
    ),
    "SourceHanSans-LICENSE.txt": (
        f"{SOURCE_HAN}/LICENSE.txt",
        "fcac737e761ec63dbfbdce11030a1780161920d80315edba9c8beff1c2bac5a2",
    ),
    "PlangothicP1-Regular.ttf": (
        f"{PLAN_REPO}/releases/download/{PLAN_TAG}/PlangothicP1-Regular.ttf",
        "550b5d0775b15405946b18f4843df439a51e69508d7e6778d94c1f7a53dc5ad6",
    ),
    "PlangothicP2-Regular.ttf": (
        f"{PLAN_REPO}/releases/download/{PLAN_TAG}/PlangothicP2-Regular.ttf",
        "681933370adfe0fc7253f77735275a82fea09fe4f8adba907bdeb46c110daf8f",
    ),
    "Plangothic-OFL.txt": (
        f"https://raw.githubusercontent.com/Fitzgerald-Porthmouth-Koenigsegg/Plangothic_Project/{PLAN_TAG}/LICENSE-OFL.txt",
        "e564f06d018e7b95bc3594c96a17f1d41865af4038c375e7aa974dd69df38602",
    ),
}
STARTUP_ENTRIES = (
    ".luna-package-version",
    "resource/fonts/SourceHanSansSC-Regular.otf",
    "resource/fonts/PlangothicP1-Regular.ttf",
    "resource/fonts/PlangothicP2-Regular.ttf",
)


def fetch_font_files(cache: Path) -> None:
    cache.mkdir(parents=True, exist_ok=True)
    for name, (url, expected) in FONT_FILES.items():
        target = cache / name
        if target.is_file() and sha256(target) == expected:
            continue
        print(f"Downloading {name}", flush=True)
        with tempfile.TemporaryDirectory(dir=cache) as temporary:
            downloaded = Path(temporary) / name
            with urlopen(url, timeout=90) as response, downloaded.open("wb") as output:
                shutil.copyfileobj(response, output)
            if sha256(downloaded) != expected:
                raise RuntimeError(f"Unexpected SHA-256 for {name}")
            downloaded.replace(target)


def prepare_payload(stage: Path, fonts: Path, pixi_bin: Path) -> None:
    for directory in ("include", "lib"):
        path = stage / directory
        if path.exists():
            shutil.rmtree(path)
    (stage / "vc_redist.x64.exe").unlink(missing_ok=True)
    for marker in (".luna-use-system-data", "portable.txt", "portable.txt.disabled"):
        (stage / marker).unlink(missing_ok=True)
    for name in (
        "concrt140.dll", "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll",
        "msvcp140_atomic_wait.dll", "msvcp140_codecvt_ids.dll", "vccorlib140.dll",
        "vcruntime140.dll", "vcruntime140_1.dll", "vcruntime140_threads.dll",
    ):
        shutil.copy2(pixi_bin / name, stage / name)

    font_dir = stage / "resource" / "fonts"
    for original in ("SarasaUiSC-Regular.ttf", "SarasaMonoSC-Regular.ttf", "LICENSE.txt"):
        (font_dir / original).unlink(missing_ok=True)
    for name in FONT_FILES:
        shutil.copy2(fonts / name, font_dir / name)
    licenses = stage / "licenses"
    licenses.mkdir(exist_ok=True)
    shutil.copy2(ROOT / "installer-shell" / "LICENSE-MPL-2.0", licenses / "installer-shell-MPL-2.0.txt")

    needed = ("lunalauncher.exe", "lunalauncher-cli.exe", "Qt6Multimedia.dll",
              "multimedia/ffmpegmediaplugin.dll", "multimedia/windowsmediaplugin.dll")
    missing = [name for name in needed if not (stage / name).is_file()]
    missing.extend(f"{module}-*.dll" for module in ("avcodec", "avformat", "avutil", "swresample", "swscale")
                   if not any(stage.glob(f"{module}-*.dll")))
    if missing:
        raise RuntimeError(f"Incomplete Windows runtime: {', '.join(missing)}")


def package(profile: str, installation: Path | None, output: Path, setup_only: bool) -> None:
    pixi_root = Path(sys.executable).parent
    pixi_bin = pixi_root / "Library" / "bin"
    seven_zip = pixi_root / "bin" / "7z.exe"
    if not seven_zip.is_file():
        raise RuntimeError("The Pixi 7zip executable is missing")

    cache = ROOT / ".cache" / "compact-windows"
    fonts = cache / "fonts"
    fetch_font_files(fonts)
    tools = ROOT / "installer-shell" / "target" / "release"
    output.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="build-", dir=cache) as temporary:
        scratch = Path(temporary)
        stage = scratch / "install"
        if installation is not None:
            shutil.copytree(installation, stage)
        else:
            env = dict(os.environ, LUNA_INSTALL_DIR=str(stage), LUNA_NEO_UI="enabled")
            for action in ("configure", "build", "install"):
                subprocess.run([sys.executable, str(ROOT / "scripts" / "pixi_meson.py"), action, profile],
                               cwd=ROOT, env=env, check=True)
        if (installation is None or os.environ.get("LUNA_NEO_UI") == "enabled") and not (stage / "luna-neo-ui.exe").is_file():
            raise RuntimeError("Incomplete Windows runtime: luna-neo-ui.exe")
        prepare_payload(stage, fonts, pixi_bin)
        version = read_launcher_version(stage)
        (stage / STARTUP_ENTRIES[0]).write_text(version + "\n", encoding="ascii")
        stem = f"LunaLauncher-Windows-x64-v{version}-Compact"
        payload = scratch / f"{stem}.7z"
        setup = scratch / f"{stem}-Setup.exe"
        options = [str(seven_zip), "a", "-t7z", "-mx=9", "-md=128m", "-mqs=on", "-mmt=4", "-bsp0"]
        # The installer can read its version and fonts without inflating the runtime.
        subprocess.run([*options, "-ms=off", str(payload), *STARTUP_ENTRIES], cwd=stage, check=True)
        excludes = [f"-x!{entry}" for entry in STARTUP_ENTRIES]
        subprocess.run([*options, "-ms=on", *excludes, str(payload), "."], cwd=stage, check=True)
        subprocess.run([str(seven_zip), "t", "-bsp0", str(payload)], check=True)
        subprocess.run([str(tools / "assemble-sfx.exe"), "--stub", str(tools / "luna-installer-shell.exe"),
                        "--payload", str(payload), "--output", str(setup)], check=True)
        subprocess.run([str(setup), "--list"], stdout=subprocess.DEVNULL, check=True)
        manifest = write_manifest(setup, stage)
        for artifact in (setup,) if setup_only else (payload, setup):
            checksum = output / f"{artifact.name}.sha256"
            checksum.write_text(f"{sha256(artifact)}  {artifact.name}\n", encoding="ascii")
            print(f"Packaged {artifact.replace(output / artifact.name)}")
        print(f"Update manifest {manifest.replace(output / manifest.name)}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=["release"])
    parser.add_argument("--installation", type=Path, help="Package an existing deployed Windows installation")
    parser.add_argument("--output-dir", type=Path, default=ROOT / "release-assets" / "compact")
    parser.add_argument("--setup-only", action="store_true", help="Publish Setup, its checksum and the update manifest")
    args = parser.parse_args()
    package(args.profile, args.installation, args.output_dir, args.setup_only)
