"""Verify a real Compact SFX and portable upgrade, using isolated fixtures only."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from api_sidecar_smoke import Sidecar


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def readback(app, data, initialize=False):
    client = Sidecar(app / 'lunalauncher-cli.exe', data)
    try:
        if initialize:
            client.ok('settings.set', scope='launcher', key='MaxMemAlloc', value=6144)
        memory = int(client.ok('settings.get', scope='launcher', key='MaxMemAlloc')['value'])
        name = client.ok('instance.info', instance='portable-test')['name']
        assert memory == 6144 and name == 'Luna 便携实例', (memory, name)
        return dict(memory=memory, name=name)
    finally:
        client.close()


def main():
    if not __debug__:
        raise RuntimeError('Enable assertions')
    base = ROOT.parents[1] / 'luna11-base/PrismLauncher/install-release'
    package = ROOT / 'build-meson-release/compact12'
    manifest = json.loads((package / 'windows-x64-update.json').read_text())
    artifact = manifest['artifacts'][0]
    setup = package / artifact['asset']
    assert sha(setup) == artifact['sha256'] and setup.stat().st_size == artifact['size']
    assert artifact['neoUi'] and manifest['version'].startswith('12.0.0-')
    report = {'package': manifest}
    with tempfile.TemporaryDirectory(prefix='luna-sfx12-') as tmp:
        root = Path(tmp)
        fresh = root / '完整解包'
        subprocess.run([setup, '--extract', fresh], cwd=root, check=True, timeout=120)
        app = root / '版本升级 (portable)'
        shutil.copytree(base, app)
        entries = [p.name for p in app.iterdir()]
        data = app / 'UserData'
        instance = data / 'instances/portable-test'
        world = instance / '.minecraft/saves/world/level.dat'
        world.parent.mkdir(parents=True)
        world.write_bytes(b'preserve-world-marker')
        (instance / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Luna 便携实例\n', encoding='utf8')
        (instance / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
        for name in ('PrismLauncher', 'PolyMC', 'multimc'):
            (data / f'{name}_nomigrate.txt').touch()
        record = dict(install_dir=str(app),entry_point='both',portable_mode=True,desktop_shortcuts=False,
                      start_menu_shortcuts=False,instance_layout='custom',installed_entries=entries)
        (app / '.luna-install.json').write_text(json.dumps(record))
        report['before'] = readback(app, data, True)
        report['oldDLL'] = sha(app / 'Luna.Download.dll')
        cmd = [setup,'--update','--update-headless','--install-dir',app,'--data-root',data,'--no-launch','--restart-entry','neo']
        for stage, flag in [('upgrade','--upgrade-to'), ('repair','--repair-version')]:
            if stage == 'repair':
                (app / 'Luna.Download.dll').unlink()
            subprocess.run([*cmd, flag, manifest['version']], cwd=root, check=True, timeout=180)
            files = ['lunalauncher.exe','lunalauncher-cli.exe','luna-neo-ui.exe','Luna.Download.dll']
            for name in files:
                assert sha(app / name) == sha(fresh / name) == sha(ROOT / 'install-webui-release' / name), name
            assert sha(app / 'Luna.Download.dll') != report['oldDLL']
            assert world.read_bytes() == b'preserve-world-marker'
            assert not (data / '.prism_launcher_update.fail').exists()
            report[stage] = readback(app, data)
            report[stage]['hashes'] = {name:sha(app / name) for name in files}
            print(stage, 'PASS', flush=True)
        subprocess.run([sys.executable, '-B', ROOT / 'tests/webui_smoke.py', '--exe',app / 'luna-neo-ui.exe'],check=True,timeout=240)
        report['repairedNeoSmoke'] = True
    (HERE / 'compact12.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf8')


if __name__ == '__main__':
    main()
