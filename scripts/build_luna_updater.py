# SPDX-License-Identifier: GPL-3.0-only
"""Build the Rust updater. Luna.Download is provided by the launcher installation."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / 'libraries/Luna.Updater'


def main():
    if sys.argv[1:] == ['--sources']:
        for source in [PROJECT / 'Cargo.toml', PROJECT / 'Cargo.lock', *sorted((PROJECT / 'src').rglob('*.rs'))]:
            print('../' + source.relative_to(ROOT).as_posix())
        return
    cargo, version, exe = sys.argv[1:]
    build = Path(exe).resolve().parent / 'updater-build/cargo'
    flags = ['--', '-C', 'target-feature=+crt-static'] if os.name == 'nt' else []
    subprocess.run([cargo, 'rustc', '--locked', '--release', '--manifest-path', PROJECT / 'Cargo.toml',
                    '--target-dir', build, *flags], env={**os.environ, 'LUNA_UPDATER_VERSION': version}, check=True)
    shutil.copy2(build / 'release' / Path(exe).name, exe)


if __name__ == '__main__':
    main()
