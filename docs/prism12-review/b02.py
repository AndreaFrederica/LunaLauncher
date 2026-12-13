# SPDX-License-Identifier: GPL-3.0-only
"""B02: read-only source comparison. No imports from the project or CI execution."""
import json
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = 'cb2a6215d'
WF = '.github/workflows/'
MAIN = WF + 'build-and-release.yml'
APP = 'scripts/pixi_appimage.py'
FLAT = 'scripts/pixi_flatpak.py'
WIN = 'scripts/pixi_sfx_compact.py'
UP = 'launcher/updater/prismupdater/PrismUpdater.cpp'
APPID = 'org.lunalauncher.LunaLauncher'


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT).decode('utf-8-sig')


def audit(old):
    files = {}
    errors = []
    checks = {}

    def read(path):
        if path not in files:
            files[path] = (git('show', BASE + ':' + path) if old else
                           (ROOT / path).read_text(encoding='utf-8-sig')).replace('\r\n', '\n')
        return files[path]

    def need(path, *items):
        for item in items:
            lines = [i for i, line in enumerate(read(path).splitlines(), 1)
                     if item in line and not line.lstrip().startswith('#')]
            if not lines:
                errors.append(f'{path}: missing {item}')
            checks.setdefault(path, []).extend(lines[:1])

    def field(path, pattern):
        m = re.search(pattern, read(path), re.M)
        if not m:
            raise ValueError(f'{path}: no match for {pattern}')
        return m[1]

    meson = field('meson.build', r"^\s*version: '([^']+)'")
    cmake = '.'.join(field('CMakeLists.txt', rf'^set\(Launcher_VERSION_{key} (\d+)\)')
                     for key in ['MAJOR', 'MINOR', 'PATCH'])
    if meson != cmake:
        errors.append('Meson/CMake version mismatch')
    need('meson.build', "launcher_name = 'LunaLauncher'", "launcher_common_name = 'LunaLauncher'",
         "launcher_display_name = 'Luna Launcher'", "launcher_app_binary_name = 'lunalauncher'",
         f"launcher_app_id = '{APPID}'", "app_bundle_dir = launcher_name + '.app/Contents'")
    need('program_info/CMakeLists.txt', 'Launcher_CommonName "LunaLauncher"',
         'Launcher_DisplayName "Luna Launcher"', f'Launcher_AppID "{APPID}"')
    need('CMakeLists.txt', 'Launcher_APP_BINARY_NAME "lunalauncher"', 'CPACK_PACKAGE_NAME "lunalauncher"',
         'CPACK_PACKAGE_VENDOR "LunaLauncher"', 'CPACK_RPM_PACKAGE_NAME "lunalauncher"')
    matrices = {k: json.loads(v)['include'] for k, v in
                re.findall(r"^ +([\w-]+)\)\s+matrix='([^']+)'", read(MAIN), re.M)}
    for key in ['windows-x64', 'linux-x64', 'macos-arm64']:
        if [r['target'] for r in matrices[key]] != [key]:
            errors.append('wrong matrix: ' + key)
    need(MAIN, "inputs.platform || 'all'", 'name: LunaLauncher-${{ matrix.target }}-${{ needs.prepare.outputs.asset_version }}',
         'path: release-assets/*', 'pattern: LunaLauncher-*', 'files: release-assets/*',
         'name: Luna Launcher ${{ needs.prepare.outputs.release_tag }}',
         'scripts/pixi_sfx_compact.py release --installation install-release --output-dir release-assets --setup-only',
         'scripts/pixi_appimage.py release --format portable', 'scripts/pixi_flatpak.py package',
         "-name '*.AppImage'", "-name '*-portable.tar.gz'", "-name '*.flatpak'",
         'install-release/LunaLauncher.app', '$app/Contents/MacOS/lunalauncher', 'lipo -verify_arch arm64',
         '-volname "Luna Launcher"', 'ASSET_VERSION: ${{ needs.prepare.outputs.asset_version }}')
    for ext in ('zip', 'dmg'):
        need(MAIN, ext + '_name="LunaLauncher-macOS-arm64-${ASSET_VERSION}.' + ext + '"',
             f'"release-assets/${ext}_name"', f'"${ext}_name.sha256"')
    need('scripts/pixi_meson.py', '"LunaLauncher.app" / "Contents" / "MacOS" / "lunalauncher"')
    for key, value in [('EXECUTABLE_NAME', 'launcher_app_binary_name'), ('GUI_IDENTIFIER', 'launcher_app_id'),
                       ('BUNDLE_NAME', 'launcher_display_name')]:
        need('program_info/meson.build', f"'MACOSX_BUNDLE_{key}', {value}")
        need('cmake/MacOSXBundleInfo.plist.in', '${MACOSX_BUNDLE_' + key + '}')
    need(WIN, 'version = read_launcher_version(stage)', 'LunaLauncher-Windows-x64-v{version}-Compact',
         'f"{stem}-Setup.exe"', 'write_manifest(setup, stage)', '(setup,) if setup_only', '{artifact.name}.sha256')
    need('scripts/windows_update_manifest.py', '"asset": setup.name', 'windows-{architecture}-update.json',
         'architecture: str = "x64"')
    need('program_info/win_install.nsi.in', 'OutFile "../@Launcher_CommonName@-Setup.exe"',
         'Name "@Launcher_DisplayName@"', '@Launcher_APP_BINARY_NAME@.exe')
    need('program_info/lunalauncher.rc.in', '"ProductName", "@Launcher_DisplayName@"',
         '"FileDescription", "@Launcher_DisplayName@"')
    need(APP, 'version = shipped_version(binary, env)', 'linux-{architecture}-appimage-update.json',
         'linux-x64-portable-update.json', 'write_manifest(image, version, neo, "x64")',
         'image.suffix + ".sha256"', 'archive.name + ".sha256"')
    prefix = "LunaLauncher-Linux-x64-{version}{'-webui' if neo else ''}"
    need(APP, prefix + '.AppImage', prefix + '-portable.tar.gz')
    need(FLAT, prefix + '.flatpak', 'linux-x64-flatpak.json', '.flatpak.sha256', 'asset=bundle.name')
    need(WF+'flatpak.yml', 'name: LunaLauncher-Flatpak-x64', 'release-assets/*.flatpak',
         'release-assets/*.flatpak.sha256', 'release-assets/linux-x64-flatpak.json')
    need(UP, 'windows-%1-update.json', 'linux-%1-appimage-update.json', 'linux-%1-portable-update.json')
    cfg = json.loads(read('scripts/flatpak/package.json'))
    if (cfg['id'], cfg['command']) != (APPID, 'lunalauncher'):
        errors.append('Flatpak identity mismatch')
    need('program_info/'+APPID+'.desktop.in', 'Name=@Launcher_DisplayName@',
         'Exec=@Launcher_APP_BINARY_NAME@ %U', 'Icon=@Launcher_AppID@')
    need('program_info/'+APPID+'.metainfo.xml.in', '<name>Luna Launcher</name>')
    need('scripts/appimage/AppRun', 'usr/bin/lunalauncher')
    archives = {}
    for target in ['Windows-MSVC', 'Windows-GCC', 'Linux-GCC']:
        path = WF + target.lower() + '.yml'
        brand = 'Prism' if old else 'Luna'
        need(path, 'name: '+brand+' Launcher ${{ steps.release_meta.outputs.version }}',
             'name: '+target+'-${{ github.sha }}', 'install-portable')
        archives[target] = []
        for variant in ['', 'Portable-']:
            prefix = brand + 'Launcher-' + target + '-' + variant
            linux = target.startswith('Linux')
            ext = '.tar.gz' if linux else '.zip'
            producer = prefix + ('${version}-${build_type}' if linux else '$version-$buildType') + ext
            consumer = prefix + "${{ steps.release_meta.outputs.version }}-${{ inputs.build_type || 'Release' }}" + ext
            need(path, '"'+producer+'"', consumer)
            archives[target].append(producer)
    paths = (git('ls-tree', '-r', '--name-only', BASE, '.github/workflows').splitlines() if old else
             [p.relative_to(ROOT).as_posix() for p in (ROOT/WF).iterdir()])
    active = sorted(p for p in paths if p.endswith(('.yml', '.yaml')))
    references = [p for p in active if re.search(r'uses:\s*\S*\.github/actions/package/', read(p))]
    if references:
        errors.append('legacy composite actions referenced: '+str(references))
    legacy = [os for os in ['windows','linux','macos'] if 'PrismLauncher' in read('.github/actions/package/'+os+'/action.yml')]
    spec = 'packaging/fedora/lunalauncher.spec'
    need(spec, 'Name:           lunalauncher', APPID+'.desktop', '%{_bindir}/lunalauncher')
    rpm = field(spec, r'^Version:\s+(\S+)')
    need('packaging/fedora/make-srpm.sh', '"$cmake_version" != "$version"', 'Version mismatch:')
    nix = {k: field('nix/unwrapped.nix', rf'^\s*{k} = "([^"]+)";') for k in ['pname','version','mainProgram','homepage']}
    nix['wrapper'] = field('nix/wrapper.nix', r'^\s*name = "([^"]+)";')
    return dict(meson=meson, cmake=cmake, matrices=matrices, auxiliary=archives,
                portable_calls=read(MAIN).count('scripts/pixi_appimage.py release --format portable'),
                workflows=active, legacy_actions=legacy, legacy_callers=references,
                windows_company=field('program_info/lunalauncher.rc.in', r'"CompanyName", "([^"]+)"'),
                fedora_spec=rpm, fedora_guard_matches=(rpm==cmake), nix=nix,
                checked_lines={k: sorted(set(v)) for k,v in checks.items()}, unexpected=errors)


if __name__ == '__main__':
    previous, current = audit(True), audit(False)
    findings = []
    if not current['fedora_guard_matches']:
        findings.append('Fedora spec differs from CMake; make-srpm version guard rejects this snapshot')
    if not current['nix']['version'].startswith(current['meson'] + '-'):
        findings.append('Nix version differs from Meson')
    if not current['nix']['wrapper'].startswith('lunalauncher-') or current['nix']['pname'] != 'lunalauncher-unwrapped':
        findings.append('Nix derivation names retain Prism branding')
    if previous['matrices'] != current['matrices']:
        findings.append('CI target matrix changed')
    report = {BASE: previous, 'worktree': current, 'findings': findings}
    Path(__file__).with_name('b02-results.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    print(json.dumps({'findings': findings, 'old_errors': previous['unexpected'], 'new_errors': current['unexpected']}, indent=2))
    # Distinguish unrecognised source layouts from known audit findings.
    if previous['unexpected'] or current['unexpected']:
        raise SystemExit(1)
