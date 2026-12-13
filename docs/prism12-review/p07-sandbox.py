# SPDX-License-Identifier: GPL-3.0-only
"""Static preflight unless --run is explicit. No host installer or registry operations."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import uuid
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
GUEST = HERE / 'p07-sandbox-guest.ps1'


def digest(path):
    with path.open('rb') as stream:
        h = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
        return h.hexdigest()


def inspect_inputs(args):
    version = re.search(r"(?m)^\s*version: '([^']+)'", (ROOT / 'meson.build').read_text('utf8'))[1]
    mode = 'compact' if args.compact else 'nsis' if args.nsis else 'shell'
    installer = args.compact or args.nsis or args.shell or ROOT / 'installer-shell/target/release/luna-installer-shell.exe'
    launcher = args.launcher
    files = {'installer.exe': installer}
    if mode == 'shell':
        launcher = launcher or ROOT / 'install-release/lunalauncher.exe'
        files['lunalauncher.exe'] = launcher
    for f in files.values():
        with f.open('rb') as stream:
            if f.suffix.lower() != '.exe' or stream.read(2) != b'MZ':
                raise ValueError(f'Expected a Windows executable: {f.name}')
    meta = dict(mode=mode, expectedVersion=version, installerName=installer.name,
                hashes={k: digest(f) for k, f in files.items()}, guestScript=digest(GUEST),
                hostScript=digest(Path(__file__)), packageChecks={}, warnings=[])
    checks = meta['packageChecks']
    if mode == 'shell':
        raw = installer.read_bytes()
        meta['shellHints'] = {key: key.encode() in raw for key in ('modrinth', '11.0.2', version)}
        if version.encode() not in raw:
            meta['warnings'].append('Shell lacks expected version literal; verify actual DisplayVersion in guest')
        if b'modrinth' not in raw:
            meta['warnings'].append('No modrinth literal found in installer')
        checks['launcher_filename'] = launcher.name == 'lunalauncher.exe'
    else:
        if launcher:
            meta['referenceLauncher'] = digest(launcher)
        if mode == 'nsis':
            checks['nsis_filename'] = installer.name == 'LunaLauncher-Setup.exe'
        else:
            checksum = installer.with_name(installer.name + '.sha256')
            manifest = installer.with_name('windows-x64-update.json')
            sha = meta['hashes']['installer.exe']
            checks['compact_filename'] = bool(re.fullmatch(
                r'LunaLauncher-Windows-x64-v' + re.escape(version) + r'(?:[-+][A-Za-z0-9.-]+)?-Compact-Setup\.exe', installer.name))
            checks['sha256_sidecar'] = checksum.is_file() and checksum.read_text('utf8').strip() == f'{sha}  {installer.name}'
            checks['windows_update_manifest'] = False
            if manifest.is_file():
                try:
                    obj = json.loads(manifest.read_text('utf-8-sig'))
                    artifact, = obj['artifacts']
                    checks['windows_update_manifest'] = (
                        obj['schemaVersion'] == obj['protocol'] == 1 and
                        installer.name == f"LunaLauncher-Windows-x64-v{obj['version']}-Compact-Setup.exe" and
                        artifact['asset'] == installer.name and artifact['sha256'] == sha and
                        artifact['size'] == installer.stat().st_size and artifact['architecture'] == 'x64' and
                        artifact['platform'] == 'windows' and type(artifact['neoUi']) is bool)
                    meta['manifestNeo'] = artifact['neoUi']
                except (KeyError, ValueError, TypeError):
                    meta['warnings'].append('Invalid Windows update manifest')
    return meta, files


def run_guest(meta, files):
    if os.name != 'nt' or not shutil.which('wsb.exe'):
        raise RuntimeError('Requires Windows Sandbox CLI wsb.exe')
    sid = str(uuid.uuid4())
    meta['session'] = sid
    with tempfile.TemporaryDirectory(prefix='Luna-P07-') as tmp:
        src, out = Path(tmp)/'in', Path(tmp)/'out'
        src.mkdir(); out.mkdir()
        for name, path in {**files, 'guest.ps1': GUEST}.items():
            target = src/name
            shutil.copyfile(path, target)
            expected = meta['guestScript'] if name == 'guest.ps1' else meta['hashes'][name]
            if digest(target) != expected or digest(path) != expected:
                raise RuntimeError('Input changed during staging: ' + name)
        (src/'job.json').write_text(json.dumps(meta), encoding='ascii')
        xml = ET.Element('Configuration')
        for option in ['Networking', 'ClipboardRedirection', 'VGpu', 'PrinterRedirection', 'AudioInput', 'VideoInput']:
            ET.SubElement(xml, option).text = 'Disable'
        mappings = ET.SubElement(xml, 'MappedFolders')
        for folder, guest, readonly in [(src, r'C:\P07In', 'true'), (out, r'C:\P07Out', 'false')]:
            mapping = ET.SubElement(mappings, 'MappedFolder')
            for key, val in [('HostFolder', str(folder)), ('SandboxFolder', guest), ('ReadOnly', readonly)]:
                ET.SubElement(mapping, key).text = val
        def wsb(action, *params, timeout=120):
            subprocess.run(['wsb.exe', action, '--id', sid, *params, '--raw'], check=True, timeout=timeout)
        wsb('start', '--config', ET.tostring(xml, encoding='unicode'))
        try:
            # This command is passed only to wsb exec, never to the host shell.
            command = (r'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile '
                       r'-NonInteractive -ExecutionPolicy Bypass -File C:\P07In\guest.ps1 -Session ' + sid)
            wsb('exec', '-r', 'System', '-c', command, timeout=1200)
            for _ in range(60):
                if (out/'done').is_file():
                    break
                time.sleep(1)
            else:
                raise RuntimeError('Guest did not signal completion; no result accepted')
            result = out/'result.json'
            if result.is_symlink() or result.stat().st_size > 256000:
                raise ValueError('Unexpected result file')
            report = json.loads(result.read_text('utf-8-sig'))
            if report['session'] != sid or report['mode'] != meta['mode']:
                raise ValueError('Wrong guest session')
            return report
        finally:
            wsb('stop')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    for name in ['shell', 'compact', 'nsis']:
        group.add_argument('--'+name, type=Path)
    parser.add_argument('--launcher', type=Path, help='Shell payload or optional exact installed EXE reference for Setup')
    parser.add_argument('--run', action='store_true', help='Explicitly launch one isolated Windows Sandbox')
    args = parser.parse_args()
    meta, files = inspect_inputs(args)
    print(json.dumps(meta, indent=2), flush=True)
    if not args.run:
        print('PREFLIGHT ONLY; no Sandbox, installation or registry checks executed.')
        return 0
    report = run_guest(meta, files)
    mode = meta['mode']
    completed = report.get('complete') is True and not report.get('error')
    p07 = completed and bool(report['protocol']) and all(v is True for v in report['protocol'].values())
    b02 = completed and bool(report['brand']) and all(v is True for v in report['brand'].values()) and all(meta['packageChecks'].values())
    summary = dict(P07=p07, B02_windows_checks=b02, fullCompactChecked=(completed and mode == 'compact'),
                   scope=mode, session=meta['session'])
    dest = HERE / f'p07-sandbox-{mode}-results.json'
    dest.write_text(json.dumps(dict(summary=summary, inputs=meta, guest=report), indent=2)+'\n', encoding='utf8')
    print(dest.name, summary, report.get('error', ''))
    for group in (meta['packageChecks'], report['protocol'], report['brand']):
        for key, value in group.items():
            if value is not True:
                print('FAILED:', key)
    return 0 if p07 and b02 else 1


if __name__ == '__main__':
    raise SystemExit(main())
