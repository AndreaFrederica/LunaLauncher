"""Build the Windows release QtGui overlay without modifying the installed Qt SDK."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

from pixi_meson import QT_VERSION, qt_tools_root, repo_root, task_env

ROOT = repo_root()
CACHE = ROOT / '.cache/qtfont'
PATCH = ROOT / f'scripts/qt/qtbase-{QT_VERSION}-windows-fonts.patch'
BUILD = CACHE / 'build'
DLL = BUILD / 'bin/Qt6Gui.dll'
SOURCE = CACHE / f'qtbase-everywhere-src-{QT_VERSION}'
VULKAN = CACHE / 'Vulkan-Headers-1.4.321'


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def fetch(name, url, expected):
    archive = CACHE / name
    if not archive.exists() or digest(archive) != expected:
        print(f'Downloading {name}', flush=True)
        urllib.request.urlretrieve(url, archive)
    if digest(archive) != expected:
        raise SystemExit(f'Invalid SHA-256 for {archive}')
    return archive


def exports(path):
    data = subprocess.check_output(['dumpbin', '/nologo', '/exports', path])
    return set(re.findall(rb'^\s*\d+\s+[\dA-F]+\s+[\dA-F]+\s+(\S+)', data, re.M))


def build():
    if sys.platform != 'win32' or QT_VERSION != '6.10.1':
        raise SystemExit('This QtGui patch targets Windows MSVC Qt 6.10.1 only')
    CACHE.mkdir(parents=True, exist_ok=True)
    env = task_env(ROOT, 'release')
    env.pop('CMAKE_PREFIX_PATH', None)
    sdk = qt_tools_root(ROOT) / 'bin/Qt6Gui.dll'
    stamp = CACHE / 'verified.txt'
    key = digest(PATCH) + digest(Path(__file__)) + digest(sdk)
    if DLL.exists() and stamp.exists() and stamp.read_text() == key + digest(DLL):
        print(f'Using validated QtGui overlay {DLL}')
        return
    archive = fetch('qtbase.tar.xz',
                    f'https://download.qt.io/archive/qt/6.10/{QT_VERSION}/submodules/{SOURCE.name}.tar.xz',
                    '5a6226f7e23db51fdc3223121eba53f3f5447cf0cc4d6cb82a3a2df7a65d265d')
    headers = fetch('vulkan.zip', 'https://codeload.github.com/KhronosGroup/Vulkan-Headers/zip/refs/tags/v1.4.321',
                    'cace1d5832fc00287c9b10b27577c41033b2c86434e884eef5c8dcea098d5118')
    prepared = CACHE / 'prepared.txt'
    if not VULKAN.exists() or not SOURCE.exists() or not prepared.exists() or prepared.read_text() != digest(PATCH):
        prepared.unlink(missing_ok=True)
        with zipfile.ZipFile(headers) as z:
            z.extractall(CACHE)
        # Avoid resolving tar.exe through PATH: Pixi and Windows ship different tar implementations.
        print(f'Extracting {archive} into {CACHE}', flush=True)
        with tarfile.open(archive, 'r:xz') as qtbase:
            qtbase.extractall(CACHE, filter='data')
        print(f'Applying {PATCH.name}', flush=True)
        # Run outside the enclosing Git worktree so paths are relative to qtbase.
        subprocess.run(['git', '-C', SOURCE, 'apply', '--no-index', '--whitespace=error', PATCH],
                       check=True, env=dict(env, GIT_CEILING_DIRECTORIES=str(CACHE)))
        prepared.write_text(digest(PATCH))
    options = ['-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_C_COMPILER=cl', '-DCMAKE_CXX_COMPILER=cl',
               '-DQT_BUILD_TESTS=OFF', '-DQT_BUILD_EXAMPLES=OFF', '-DFEATURE_zstd=OFF',
               '-DFEATURE_vulkan=ON', f'-DVulkan_INCLUDE_DIR={VULKAN / "include"}',
               '-DCMAKE_JOB_POOLS=link=1', '-DCMAKE_JOB_POOL_LINK=link', f'-DCMAKE_INSTALL_PREFIX={CACHE / "install"}']
    options += [f'-DFEATURE_system_{lib}=OFF' for lib in ('zlib', 'png', 'harfbuzz', 'freetype', 'jpeg', 'pcre2')]
    config = CACHE / 'configured.txt'
    if not (BUILD / 'build.ninja').exists() or not config.exists() or config.read_text() != str(options):
        subprocess.run(['cmake', '-S', SOURCE, '-B', BUILD, '-G', 'Ninja', *options], check=True, env=env)
        config.write_text(str(options))
    subprocess.run(['cmake', '--build', BUILD, '--target', 'Gui', '--parallel', os.getenv('LUNA_BUILD_JOBS', '8')],
                   check=True, env=env)
    required = exports(sdk)
    missing = required - exports(DLL)
    if not required or missing:
        raise SystemExit(f'QtGui export mismatch: {len(missing)} missing, e.g. {sorted(missing)[:5]}')
    print(f'Validated {len(required)} QtGui exports')
    stamp.write_text(key + digest(DLL))


def test():
    qt = qt_tools_root(ROOT)
    directory = CACHE / 'probe'
    directory.mkdir(exist_ok=True)
    env = task_env(ROOT, 'release')
    env['QT_QPA_PLATFORM'] = 'windows'
    env['QT_PLUGIN_PATH'] = str(qt / 'plugins')
    exe = directory / 'font_probe.exe'
    subprocess.run(['cl', '/nologo', '/std:c++17', '/Zc:__cplusplus', '/permissive-', '/EHsc', '/MD',
                    f'/I{qt / "include"}', ROOT / 'scripts/qt/font_probe.cpp', '/link',
                    f'/LIBPATH:{qt / "lib"}', 'Qt6Widgets.lib', 'Qt6Gui.lib', 'Qt6Core.lib', 'Psapi.lib'],
                   cwd=directory, env=env, check=True)
    shutil.copy2(DLL, directory / DLL.name)
    for case in ('pair', 'duplicate', 'missing', 'fluent', 'fluent'):
        subprocess.run([exe, case], cwd=directory, env=env, timeout=90, check=True)


if __name__ == '__main__':
    build()
    if '--test' in sys.argv:
        test()
