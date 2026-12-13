"""F02: generate an inert encrypted MITE-shaped ZIP for the nested importer smoke."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from nested_pack_import_smoke import main, zip_bytes, sha


def exercise(source):
    with tempfile.TemporaryDirectory(prefix='luna-f02-') as tmp:
        root = Path(tmp)
        exe = root / 'runtime/lunalauncher-cli.exe'
        shutil.copytree(source, exe.parent, ignore=shutil.ignore_patterns('*.pdb', '*.cfg', 'accounts.json', 'instances'))
        print('CLI SHA256', sha(exe.read_bytes()), flush=True)
        name = '1.6.4-MITE'
        version = root / '.minecraft/versions' / name
        (version / 'mods').mkdir(parents=True)
        profile = dict(id=name, minecraftVersion='1.6.4', mainClass='net.xiaoyu233.fml.relaunch.client.Main',
                       libraries=[dict(name='net.xiaoyu233.fishmodloader:fishmodloader:v3.4.4')],
                       minecraftArguments='--gameDir ${game_directory}', javaVersion=dict(majorVersion=17))
        (version / (name + '.json')).write_text(json.dumps(profile), encoding='utf8')
        (version / (name + '.jar')).write_bytes(zip_bytes({'net/xiaoyu233/fml/relaunch/client/Main.class': bytes.fromhex('cafebabe0000003d')}))
        (version / 'mods/fixture.jar').write_bytes(zip_bytes({'fixture.txt': b'test'}))
        inner = root / 'MITE.zip'
        subprocess.run(['7z', 'a', '-tzip', '-mem=ZipCrypto', '-pfixture', str(inner), '.minecraft'],
                       cwd=root, check=True, stdout=subprocess.DEVNULL)
        with zipfile.ZipFile(inner) as z:
            assert all(i.flag_bits & 1 for i in z.infolist() if not i.is_dir())
        outer = root / 'wrapper.zip'
        outer.write_bytes(zip_bytes({inner.name: inner.read_bytes()}))
        main(argparse.Namespace(exe=exe, archive=outer, password='fixture'))


if __name__ == '__main__':
    exercise(Path(sys.argv[1]).resolve())
