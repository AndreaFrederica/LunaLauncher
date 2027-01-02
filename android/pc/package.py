# SPDX-License-Identifier: MPL-2.0
"""Package the local NeoUI build with an Electron Windows x64 distribution."""
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile
import json
import shutil
import sys
import tempfile

here = Path(__file__).resolve().parent
android = here.parent
spa = android.parent / 'neo-ui/dist/spa'
version = json.loads((here / 'package.json').read_text())['devDependencies']['electron']
output = android / 'build/LunaLink-win-x64.zip'


def package(runtime):
    if (runtime / 'version').read_text().strip().lstrip('v') != version:
        raise ValueError(f'Expected Electron {version}')
    if not (spa / 'index.html').is_file():
        raise ValueError('Build NeoUI first with pixi run --locked webui-assets')
    output.parent.mkdir(exist_ok=True)
    with ZipFile(output, 'w', ZIP_DEFLATED, compresslevel=5) as archive:
        for file in runtime.rglob('*'):
            name = file.relative_to(runtime).as_posix()
            if not file.is_file() or name == 'resources/default_app.asar' or name.startswith('resources/app/'):
                continue
            archive.write(file, 'LunaLink/' + ('LunaLink.exe' if name == 'electron.exe' else name))
        prefix = 'LunaLink/resources/app/'
        for file in here.iterdir():
            if file.suffix in {'.html', '.mjs', '.js', '.cjs'} or file.name == 'package.json':
                archive.write(file, prefix + file.name)
        for file in spa.rglob('*'):
            if file.is_file():
                archive.write(file, prefix + 'spa/' + file.relative_to(spa).as_posix())
        archive.write(android / 'REMOTE.zh-CN.md', 'LunaLink/README.zh-CN.md')
        archive.getinfo('LunaLink/LunaLink.exe')
    print(output)


if __name__ == '__main__':
    if len(sys.argv) == 2:
        with tempfile.TemporaryDirectory() as tmp:
            with ZipFile(sys.argv[1]) as dist:
                dist.extractall(tmp)
            package(Path(tmp))
    else:
        package(here / 'node_modules/electron/dist')
