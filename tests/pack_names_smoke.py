# SPDX-License-Identifier: GPL-3.0-only
"""Exercise pack name resolution against an isolated launcher sidecar."""
import argparse
import hashlib
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
from pathlib import Path
import tempfile
import zipfile

from api_sidecar_smoke import Sidecar


def main(exe, archive_path=None):
    with tempfile.TemporaryDirectory(prefix='luna-pack-names-') as tmp:
        root = Path(tmp)
        store = root / 'packs'
        client = b'fixture'
        assets = b'{"objects":{}}'
        class Mirror(BaseHTTPRequestHandler):
            def log_message(self, *_): pass

            def do_GET(self):
                body = responses.get(self.path)
                if body is None:
                    self.send_error(404)
                    return
                if isinstance(body, dict):
                    body = json.dumps(body).encode()
                self.send_response(200)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        server = ThreadingHTTPServer(('127.0.0.1', 0), Mirror)
        base = f'http://127.0.0.1:{server.server_port}'
        mc = dict(uid='net.minecraft', name='Minecraft')
        version = dict(version='1.20.1', releaseTime='2023-06-12T00:00:00Z', type='release')
        responses = {
            '/index.json': dict(formatVersion=1, packages=[mc]),
            '/net.minecraft/index.json': dict(formatVersion=1, **mc, versions=[version]),
            '/net.minecraft/1.20.1.json': dict(formatVersion=1, **mc, **version, libraries=[], compatibleJavaMajors=[17],
                mainJar=dict(name='com.mojang:minecraft:1.20.1:client', downloads=dict(artifact=dict(
                    url=base+'/client.jar', sha1=hashlib.sha1(client).hexdigest(), size=len(client)))),
                mainClass='net.minecraft.client.main.Main', minecraftArguments='--gameDir ${game_directory}',
                assetIndex=dict(id='fixture', url=base+'/assets.json', sha1=hashlib.sha1(assets).hexdigest(), size=len(assets), totalSize=0)),
            '/assets.json': assets, '/client.jar': client,
        }
        threading.Thread(target=server.serve_forever, daemon=True).start()
        profile = root / 'data'
        profile.mkdir()
        (profile / 'lunalauncher.cfg').write_text('[General]\nJavaPath=legacy-java-11\n', encoding='utf-8')
        s = Sidecar(exe, profile)
        try:
            assert s.ok('settings.get', scope='launcher', key='AutomaticJavaSwitch')['value'] is True
            assert s.ok('settings.get', scope='launcher', key='AutomaticJavaDownload')['value'] is False
            s.ok('settings.set', scope='launcher', key='MetaURLOverride', value=base)
            s.ok('instance-store.add', id='mmc', name='MMC', path=str(store), format='prism', enabled=True, writable=True)

            def check(filename, files, expected, **params):
                path = root / filename
                with zipfile.ZipFile(path, 'w') as archive:
                    for key, value in files.items():
                        archive.writestr(key, json.dumps(value) if isinstance(value, dict) else value)
                result = s.ok('instance.import', source=str(path), targetStoreId='mmc', **params)
                cfg = store / expected / 'instance.cfg'
                assert cfg.is_file(), (result, list(store.iterdir()))
                print(filename, '->', expected, flush=True)
                return result

            cf = dict(manifestType='minecraftModpack', manifestVersion=1, version='1', name='CF 测试',
                      minecraft=dict(version='1.20.1', modLoaders=[]), files=[], overrides='overrides')
            files = {'manifest.json': cf, 'overrides/config/test.cfg': 'ok'}
            imported = check('cf.zip', files, 'CF 测试 1')
            scope = dict(scope='instance', instance=imported['id'])
            assert s.ok('instance.inspectImport', source=str(root/'cf.zip'))['suggestedName'] == 'CF 测试 1'
            if archive_path:
                original = s.ok('instance.inspectImport', source=str(archive_path))
                assert original['suggestedName'] == 'NovaEngineering-World 1.20.0-b', original.keys()
                assert original['iconSource'] == 'fancymenu'
                with zipfile.ZipFile(archive_path) as archive:
                    icons = {p:archive.read(p) for p in archive.namelist() if '/minecraftwindow/icons/' in p}
                    fixture = json.loads(archive.read('manifest.json'))
                # Retain identity and icon bytes, use the local mirror instead of live Forge and mod downloads.
                fixture.update(files=[], minecraft=cf['minecraft'])
                digest = hashlib.sha256(next(data for key,data in icons.items() if key.endswith('icon32x32.png'))).hexdigest()
                nova = check('sample (3).zip', {'manifest.json':fixture, **icons}, 'Explicit Nova', name='Explicit Nova')
                cfg = store/'Explicit Nova'/'instance.cfg'
                before = cfg.read_bytes()
                assert ('iconKey=pack_'+digest).encode() in before, before[:300]
                assert (profile/'icons'/('pack_'+digest+'.png')).is_file()
                assert s.ok('instance.inferName', instance=nova['id'])['suggestedName'] == original['suggestedName']
                assert before == cfg.read_bytes()
                assert s.ok('instance.icon', instance=nova['id'])['dataUrl'].startswith('data:image/png')
                check('automatic.zip', {'manifest.json':fixture, **icons}, original['suggestedName'])
                started = s.call('launcher/execute', {'operation':'neo.task.start', 'parameters':{
                    'operation':'instance.import', 'parameters':{'source':str(root/'automatic.zip'), 'targetStoreId':'mmc'}}})
                assert started['ok'], started
                task = started['data']
                deadline = time.monotonic() + 45
                while not task.get('finished') and time.monotonic() < deadline:
                    time.sleep(.15)
                    task = s.ok('neo.task.status', taskId=task['taskId'])
                assert task['state'] == 'succeeded', str(task)[:400]
                created = task['createdInstanceId']
                assert s.ok('instance.get', instance=created)['name'] == original['suggestedName']
                assert s.ok('instance.icon', instance=created)['icon'] == 'pack_'+digest
                suggestion = s.ok('instance.inferName', instance=created)
                s.ok('instance.rename', instance=created, name=suggestion['suggestedName']+' edited')
                assert s.ok('instance.get', instance=created)['name'].endswith(' edited')
                assert s.ok('instance.icon', instance=created)['icon'] == 'pack_'+digest
                print('NeoUI async import and confirmed rename passed')
                print('Original archive preview, icon selection, read-only inference and automatic naming passed')

            for value in (True, False):
                s.ok('settings.set', **scope, key='IgnoreJavaCompatibility', value=value)
                settings = {row['key']: row['value'] for row in s.ok('settings.list', **scope)}
                assert settings['IgnoreJavaCompatibility'] == value, settings['IgnoreJavaCompatibility']
            assert not s.ok('settings.get', scope='launcher', key='IgnoreJavaCompatibility')['value']
            assert settings['JavaPath'] == 'legacy-java-11' and settings['AutomaticJava']
            s.ok('settings.set', **scope, key='IgnoreJavaCompatibility', value=True)
            check('outer.zip', {'modpack.zip': (root / 'cf.zip').read_bytes()}, 'CF 测试 1(1)')
            check('copy.zip', files, 'CF 测试 1(2)')
            check('custom.zip', files, 'Explicit', name='Explicit')
            cf.pop('name')
            check('missing.v1.zip', files, 'missing.v1')
            cf['name'] = '   '
            check('blank (3).zip', files, 'blank', name='   ')
            cf['name'] = 'Already v1'
            check('version.zip', files, 'Already v1')
            cf['name'] = 'CF/Pack: Test'
            check('invalid.zip', files, 'CF-Pack- Test 1')
            mr = dict(formatVersion=1, game='minecraft', versionId='1', name='MR Pack', files=[], dependencies={'minecraft':'1.20.1'})
            check('mr.mrpack', {'modrinth.index.json': mr, 'overrides/config/test.cfg':'ok'}, 'MR Pack 1')
            mmc = {'Wrapped/instance.cfg': '[General]\nname=MMC Pack\nInstanceType=OneSix\n',
                   'Wrapped/mmc-pack.json': {'formatVersion': 1, 'components':[{'uid':'net.minecraft','version':'1.20.1'}]}}
            check('mmc.zip', mmc, 'MMC Pack')
            mmc['Wrapped/instance.cfg'] = '[General]\nInstanceType=OneSix\n'
            check('UnnamedMMC.zip', mmc, 'UnnamedMMC')
            check('Technic.zip', {'bin/version.json': {'inheritsFrom':'1.20.1', 'libraries':[]}}, 'Technic')
            meta = dict(id='Custom', minecraftVersion='1.20.1', mainClass='example.CustomMain', libraries=[],
                        minecraftArguments='--gameDir ${game_directory}', javaVersion={'majorVersion':17})
            jar = io.BytesIO()
            with zipfile.ZipFile(jar, 'w') as z:
                z.writestr('example/CustomMain.class', bytes.fromhex('cafebabe0000003d'))
            check('PCL.zip', {'.minecraft/versions/Custom/Custom.json': meta,
                              '.minecraft/versions/Custom/Custom.jar': jar.getvalue()}, 'Custom')
            s.ok('instance-store.add', id='raw', name='Raw', path=str(root/'raw'), format='vanilla-compatible', enabled=True, writable=True)
            for filename, expected in [('PCL.zip', 'Custom'), ('cf.zip', 'CF 测试 1'), ('mr.mrpack', 'MR Pack 1'),
                                       ('mmc.zip', 'MMC Pack'), ('Technic.zip', 'Technic')]:
                result = s.ok('instance.import', source=str(root/filename), targetStoreId='raw')
                assert Path(result['root']).name == expected, result
                print('vanilla:', filename, '->', expected, flush=True)
            s.ok('settings.set', scope='launcher', key='AutomaticJavaSwitch', value=False)
            s.close()
            s = Sidecar(exe, profile)
            if archive_path:
                assert s.ok('instance.inferName', instance=nova['id'])['suggestedName'] == original['suggestedName']
                assert s.ok('instance.get', instance=nova['id'])['name'] == 'Explicit Nova'
                assert s.ok('instance.icon', instance=nova['id'])['dataUrl'].startswith('data:image/png')
            assert s.ok('settings.get', scope='launcher', key='AutomaticJavaSwitch')['value'] is False
            assert s.ok('settings.get', **scope, key='IgnoreJavaCompatibility')['value'] is True
            assert not s.ok('settings.get', scope='launcher', key='IgnoreJavaCompatibility')['value']
            print('Java settings persisted across restart, global and instance flags isolated')
        finally:
            server.shutdown()
            server.server_close()
            s.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--nova', type=Path)
    args = parser.parse_args()
    main(args.exe.resolve(), args.nova)
