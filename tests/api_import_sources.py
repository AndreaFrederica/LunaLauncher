# SPDX-License-Identifier: MPL-2.0
"""Exercise instance.import through the real MCP bridge with loopback mirrors only.

python tests/api_import_sources.py --exe install-release/lunalauncher-cli.exe
"""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import re
from pathlib import Path
import tempfile
import threading
import time
from urllib.parse import parse_qs, urlsplit
import zipfile

from api_sidecar_smoke import Sidecar


def archive(marker):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as pack:
        pack.writestr('instance.cfg', '[General]\nInstanceType=OneSix\nname=Fixture\n')
        pack.writestr('mmc-pack.json', '{"formatVersion":1,"components":[]}')
        pack.writestr('minecraft/config/marker.txt', marker)
    return buf.getvalue()


def check(executable, root):
    profile = root / 'profile'
    profile.mkdir()
    store = root / 'instances'
    downloads = root / 'downloads'
    downloads.mkdir()
    local = root / 'local pack.zip'
    local.write_bytes(archive('local'))
    restricted = root / 'renamed.zip'
    restricted.write_bytes(archive('restricted'))
    digest = hashlib.sha1(restricted.read_bytes()).hexdigest()
    hits = []
    unexpected = []

    class Mirror(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            request = urlsplit(self.path)
            hits.append(request.path)
            body = routes.get(request.path)
            if request.path == '/cf/mods/search' and parse_qs(request.query) != {
                    'gameId': ['432'], 'classId': ['4471'], 'slug': ['fixture']}:
                body = None
            if request.path == '/client.jar':
                time.sleep(1)  # Keep optional game downloads observable while the task is polled.
            if body is None:
                unexpected.append(self.path)
                self.send_error(404)
                return
            binary = isinstance(body, bytes)
            if not binary:
                body = json.dumps(body).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/zip' if binary else 'application/json')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            try:
                self.wfile.write(body)
            except (ConnectionResetError, BrokenPipeError):
                if request.path != '/client.jar':
                    raise

    server = ThreadingHTTPServer(('127.0.0.1', 0), Mirror)
    base = f'http://127.0.0.1:{server.server_port}'
    mr = 'https://modrinth.com/modpack/fixture'
    cf = 'https://www.curseforge.com/minecraft/modpacks/fixture/files/'
    blocked = dict(modId=42, fileName='luna-restricted-fixture.zip', downloadUrl=None,
                   hashes=[dict(algo=99, value='bad'), dict(algo=1, value=digest)])
    routes = {
        '/mr/project/fixture/version': [dict(files=[dict(url=base + '/wrong.zip'),
                                                     dict(primary=True, url=base + '/latest.zip')]),
                                        dict(files=[dict(url=base + '/wrong.zip')])],
        '/mr/version/v1': dict(files=[dict(url=base + '/pinned.zip')]),
        '/mr/version/unsafe': dict(files=[dict(url=local.as_uri())]),
        '/mr/version/empty': dict(files=[]),
        '/mr/project/empty/version': [],
        '/cf/mods/search': dict(data=[dict(slug='wrong', id=41), dict(slug='fixture', id=42)]),
        '/cf/mods/42/files/10': dict(data=dict(id=10, modId=42, downloadUrl=base + '/cf.zip')),
        '/cf/mods/42/files/11': dict(data=dict(blocked, id=11)),
        '/cf/mods/42/files/12': dict(data=dict(blocked, id=12, hashes=[dict(algo=1, value='bad')])),
        '/cf/mods/42/files/13': dict(data=dict(blocked, id=13, fileName='../escape.zip')),
        '/cf/mods/42/files/14': dict(data=dict(id=14, downloadUrl=local.as_uri())),
        '/cf/mods/42/files/15': dict(data=dict(id=16, downloadUrl=base + '/wrong.zip')),
        **{f'/{key}.zip': archive(key) for key in ('latest', 'pinned', 'cf', 'direct')},
    }
    (profile / 'lunalauncher.cfg').write_text(
        '[General]\nLanguage=en_US\nLocalServiceCache=false\nCurseForgeDownloadBrowser=System\n'
        f'DownloadsDir={downloads.as_posix()}\nModrinthMirror=2\nModrinthMirrorURL={base}/mr\n'
        f'CurseForgeMirror=2\nCurseForgeMirrorURL={base}/cf\n', encoding='utf-8')
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    sidecar = None
    try:
        sidecar = Sidecar(executable, profile)
        sidecar.ok('instance-store.add', id='fixture', name='Fixture', path=str(store),
                   format='prism', enabled=True, writable=True)

        def start(source, name):
            return sidecar.start('instance.import', source=source, name=name, group='Imports',
                                 targetStoreId='fixture', copyTemplateDir=False, downloadGameFiles=False)

        def receive(request):
            return sidecar.receive(lambda m: m.get('id') == request or (
                m.get('method') == 'launcher/event' and m['params'].get('kind') == 'input'
                and m['params'].get('requestId') == request))

        def finish(request, name, marker=None):
            message = receive(request)
            assert 'result' in message, message
            result = message['result']
            if marker is None:
                assert not result['ok'] and result['exitCode'] and result['error'], result
                assert not (store / name).exists(), name
                return
            assert result['ok'] and result['exitCode'] == 0, result
            data = result['data']
            assert data['id'] and data['format'] == 'prism' and data['name'] == name, data
            dest = Path(data['root'])
            assert dest.resolve().parent == store.resolve(), data
            assert (dest / 'minecraft/config/marker.txt').read_text() == marker, data

        for name, source, marker in [('Local', str(local), 'local'), ('FileUrl', local.as_uri(), 'local'),
                                     ('Direct', base + '/direct.zip', 'direct'),
                                     ('Latest', mr + '/?ref=fixture#info', 'latest'),
                                     ('Pinned', mr + '/version/v1', 'pinned'), ('Curse', cf + '10', 'cf')]:
            finish(start(source, name), name, marker)
        for i, source in enumerate([mr + '/version/unsafe', mr + '/version/empty',
                                    'https://modrinth.com/modpack/empty', mr + '/version/a%2Fb',
                                    cf + 'invalid', cf + '12', cf + '13', cf + '14', cf + '15',
                                    'ftp://127.0.0.1/pack.zip', 'https://user:pass@modrinth.com/modpack/fixture']):
            name = f'Rejected{i}'
            finish(start(source, name), name)

        # Trust must be checked before provider resolution, overrides or commit.
        # Use only a marker file, not an executable mod.
        custom = root / 'embedded.zip'
        bundled = ['custom/mods/nested/embedded.jar'] + [f'custom/mods/extra-{i:03}.jar' for i in range(75)]
        with zipfile.ZipFile(custom, 'w') as pack:
            pack.writestr('manifest.json', json.dumps(dict(manifestType='minecraftModpack', manifestVersion=1,
                          name='Fixture', minecraft=dict(version='1.20.1', modLoaders=[]), files=[], overrides='custom')))
            for file in bundled:
                pack.writestr(file, b'fixture')
            pack.writestr('custom/config/marker.txt', 'accepted')
        external = root / 'external.mrpack'
        long_path = 'mods/' + 'nested/' * 36 + 'external.jar'
        with zipfile.ZipFile(external, 'w') as pack:
            pack.writestr('modrinth.index.json', json.dumps(dict(formatVersion=1, game='minecraft', versionId='test',
                          name='External', dependencies=dict(minecraft='1.20.1'), files=[dict(path=long_path,
                          hashes=dict(sha512=hashlib.sha512(b'fixture').hexdigest()), fileSize=7,
                          downloads=['https://cdn.modrinth.com/fixture', base + '/must-not-download'])])))
            pack.writestr('client-overrides/mods/hidden.jar', b'fixture')
            pack.writestr('overrides/coremods/core.jar', b'fixture')
            pack.writestr('overrides/nilmods/nil.jar', b'fixture')
        for path, expected in [(custom, bundled),
                               (external, [long_path, 'client-overrides/mods/hidden.jar',
                                           'overrides/coremods/core.jar', 'overrides/nilmods/nil.jar'])]:
            name = 'Decline-' + path.stem
            request = start(str(path), name)
            message = receive(request)
            assert 'params' in message, message
            prompt = message['params']
            assert prompt['choices'] == ['Cancel', 'Continue'], prompt
            assert all(file in prompt['prompt'] for file in expected), prompt
            context = prompt['context']
            assert context['type'] == 'untrusted-pack' and context['fileCount'] == len(expected), context
            assert sorted(context['files']) == sorted(expected) and not context['truncated'], context
            sidecar.call('launcher/respond', dict(interactionId=prompt['interactionId'], value=0))
            finish(request, name)

        request = start(str(custom), 'AcceptedDirect')
        prompt = receive(request)['params']
        assert prompt['context']['type'] == 'untrusted-pack', prompt
        sidecar.call('launcher/respond', dict(interactionId=prompt['interactionId'], value=1))
        finish(request, 'AcceptedDirect', 'accepted')

        # NeoUI uses the queued task adapter rather than the direct MCP callback.
        for name, choice in [('RejectedNeo', 0), ('Trusted', 1)]:
            task = sidecar.call('launcher/execute', dict(operation='neo.task.start', parameters=dict(
                operation='instance.import', parameters=dict(
                source=str(custom), name=name, targetStoreId='fixture', copyTemplateDir=False, downloadGameFiles=False))))['data']
            deadline = time.monotonic() + 30
            answered = False
            while not task['finished']:
                assert time.monotonic() < deadline, task
                if task.get('interaction'):
                    prompt = task['interaction']
                    assert not answered and prompt['choices'] == ['Cancel', 'Continue'], prompt
                    assert prompt['context']['type'] == 'untrusted-pack', prompt
                    assert prompt['context']['files'] == sorted(bundled) and not prompt['context']['truncated'], prompt
                    sidecar.ok('neo.task.respond', taskId=task['taskId'], interactionId=prompt['interactionId'], value=choice)
                    answered = True
                time.sleep(.05)
                task = sidecar.ok('neo.task.status', taskId=task['taskId'])
            assert answered, task
            if not choice:
                assert task['state'] == 'cancelled' and not task['createdInstanceId'], task
                assert not task['createdInstanceReference'], task
                assert not (store / name).exists()
                continue
            assert task['state'] == 'succeeded', task
            legacy, ref = task['createdInstanceId'], task['createdInstanceReference']
            assert re.fullmatch(r'uuid:[0-9a-f]{32}', ref), task
            info = sidecar.ok('instance.info', instance=legacy)
            assert (info['id'], info['reference'], 'uuid:' + info['uuid']) == (legacy, ref, ref), info
            created = sidecar.ok('instance.get', instance=ref)
            dest = Path(info['root'])
            assert created['id'] == legacy and Path(created['paths']['root']).resolve() == dest.resolve(), created
            assert dest.resolve().parent == store.resolve()
            assert (dest / 'minecraft/config/marker.txt').read_text() == 'accepted'
        # The generic update confirmation must not imply trust in a new archive.
        installed = task['createdInstanceId']
        for key, value in {'ManagedPack': True, 'ManagedPackType': 'flame', 'ManagedPackID': '42'}.items():
            sidecar.ok('settings.set', scope='instance', instance=installed, key=key, value=value)
        before = sidecar.ok('instance.managed-pack.info', instance=installed)
        marker = dest / 'minecraft/config/marker.txt'
        marker.write_text('user change')
        request = sidecar.start('instance.managed-pack.update', instance=installed, source=str(custom),
                                versionId='2', confirm=True)
        prompt = receive(request)['params']
        assert prompt['context']['type'] == 'untrusted-pack', prompt
        sidecar.call('launcher/respond', dict(interactionId=prompt['interactionId'], value=0))
        result = receive(request)['result']
        assert not result['ok'] and marker.read_text() == 'user change', result
        assert sidecar.ok('instance.managed-pack.info', instance=installed) == before
        assert '/must-not-download' not in hits
        print('PASS: bundled and external pack trust, rejection before download, explicit async acceptance')

        def update(target, expected='succeeded', skip=False, rename=None, **params):
            response = sidecar.call('launcher/execute', dict(operation='neo.task.start', parameters=dict(
                operation='instance.managed-pack.update', parameters=dict(instance=target, confirm=True, **params))))
            assert response['ok'], response
            task = response['data']
            deadline = time.monotonic() + 30
            skipped = False
            renamed = False
            while not task['finished']:
                assert time.monotonic() < deadline, task
                if skip and not skipped and task.get('canSkipGameFiles'):
                    sidecar.ok('neo.task.cancel', taskId=task['taskId'], skipGameFiles=True)
                    skipped = True
                if task.get('interaction'):
                    prompt = task['interaction']
                    if rename:
                        assert not renamed and rename in prompt['prompt'], prompt
                        renamed = True
                    else:
                        assert prompt.get('context', {}).get('type') == 'untrusted-pack', prompt
                    sidecar.ok('neo.task.respond', taskId=task['taskId'], interactionId=prompt['interactionId'], value=int(renamed))
                time.sleep(.05)
                task = sidecar.ok('neo.task.status', taskId=task['taskId'])
            assert task['state'] == expected and not task['createdInstanceId'], task
            assert task['instanceReference'] == target, task
            assert skipped == skip and renamed == bool(rename), task

        sidecar.ok('settings.set', scope='launcher', key='DownloadGameFilesDuringInstanceCreation', value=False)
        ref = sidecar.ok('instance.info', instance=installed)['reference']
        update(ref, 'cancelled', source=str(custom))
        update(ref, 'failed', source=str(local))
        assert marker.read_text() == 'user change'
        routes['/cf/mods/42/files/20/changelog'] = dict(data='<p>Change</p>')
        assert sidecar.ok('instance.managed-pack.changelog', instance=ref, versionId='20')['changelog'] == '<p>Change</p>'
        cf_update = root / 'pack.zip'
        with zipfile.ZipFile(cf_update, 'w') as pack:
            pack.writestr('manifest.json', json.dumps(dict(manifestType='minecraftModpack', manifestVersion=1,
                          name='Fixture', version='2', minecraft=dict(version='1.20.1', modLoaders=[]), files=[], overrides='overrides')))
            pack.writestr('overrides/config/marker.txt', 'updated')
        update(ref, source=str(cf_update))
        assert marker.read_text() == 'updated'
        assert sidecar.ok('instance.managed-pack.info', instance=ref)['versionName'] == '2'
        routes['/cf/pack.zip'] = cf_update.read_bytes()
        routes['/cf/mods/42/files'] = dict(data=[dict(modId=42, id=20, fileDate='2026-01-01T00:00:00Z',
            gameVersions=['1.20.1'], displayName='Fixture 2', fileName='pack.zip', releaseType=1,
            hashes=[dict(algo=1, value=hashlib.sha1(routes['/cf/pack.zip']).hexdigest())], downloadUrl=base+'/cf/pack.zip')])
        assert sidecar.ok('instance.managed-pack.versions', instance=ref)[0]['versionId'] == '20'
        update(ref, versionId='20')
        assert sidecar.ok('instance.managed-pack.info', instance=ref)['versionId'] == '20'

        def mrpack(version):
            path = root / f'{version}.mrpack'
            with zipfile.ZipFile(path, 'w') as pack:
                pack.writestr('modrinth.index.json', json.dumps(dict(formatVersion=1, game='minecraft', versionId=version,
                              name='Local MR', dependencies=dict(minecraft='1.20.1'), files=[])))
                pack.writestr('overrides/config/marker.txt', version)
            return path

        created = sidecar.ok('instance.import', source=str(mrpack('one')), name='Custom name',
                             targetStoreId='fixture', copyTemplateDir=False, downloadGameFiles=False)
        ref = created['reference']
        marker = Path(created['root']) / 'minecraft/config/marker.txt'
        routes['/two.mrpack'] = mrpack('two').read_bytes()
        url = base + '/two.mrpack'
        sidecar.ok('settings.set', scope='instance', instance=ref, key='ManagedPackURL', value=url)
        update(ref, source=url)
        info = sidecar.ok('instance.managed-pack.info', instance=ref)
        assert info['url'] == url and info['versionName'] == 'two' and marker.read_text() == 'two', info
        sidecar.ok('settings.set', scope='instance', instance=ref, key='ManagedPackID', value='fixture1')
        body = routes['/three.mrpack'] = mrpack('three').read_bytes()
        routes['/mr/project/fixture1/version'] = [dict(project_id='fixture1', id='version3', name='Release 3',
            version_number='3', version_type='release', date_published='2026-01-01T00:00:00Z', changelog='**New**',
            game_versions=['1.20.1'], loaders=['fabric'], files=[dict(filename='three.mrpack', primary=True,
            url=base + '/three.mrpack', hashes=dict(sha512=hashlib.sha512(body).hexdigest()))])]
        versions = sidecar.ok('instance.managed-pack.versions', instance=ref)
        assert versions[0]['changelog'] == '**New**', versions
        count = len(sidecar.ok('instance.list'))
        update(ref, versionId=versions[0]['versionId'])
        info = sidecar.ok('instance.managed-pack.info', instance=ref)
        assert info['versionName'] == 'Release 3' and info['versionId'] == 'version3', info
        assert marker.read_text() == 'three' and sidecar.ok('instance.info', instance=ref)['name'] == 'Custom name'
        sidecar.ok('instance.rename', instance=ref, name='Local MR Release 3')
        sidecar.ok('instance.group', instance=ref, group='Packs')
        routes['/mr/project/fixture1/version'][0].update(id='version3b', name='Release 3b')
        update(ref, versionId='version3b', rename='Local MR Release 3b')
        renamed = sidecar.ok('instance.info', instance=ref)
        assert renamed['name'] == 'Local MR Release 3b' and renamed['group'] == 'Packs', renamed
        mc = dict(uid='net.minecraft', name='Minecraft')
        release = dict(version='1.20.1', releaseTime='2023-06-12T00:00:00Z', type='release')
        client, assets = b'client', b'{"objects":{}}'
        routes.update({
            '/index.json': dict(formatVersion=1, packages=[mc]),
            '/net.minecraft/index.json': dict(formatVersion=1, **mc, versions=[release]),
            '/net.minecraft/1.20.1.json': dict(formatVersion=1, **mc, **release, libraries=[], compatibleJavaMajors=[17],
                mainJar=dict(name='com.mojang:minecraft:1.20.1:client', downloads=dict(artifact=dict(
                    url=base+'/client.jar', sha1=hashlib.sha1(client).hexdigest(), size=len(client)))),
                mainClass='net.minecraft.client.main.Main', minecraftArguments='--gameDir ${game_directory}',
                assetIndex=dict(id='fixture', url=base+'/assets.json', sha1=hashlib.sha1(assets).hexdigest(), size=len(assets), totalSize=0)),
            '/assets.json': assets, '/client.jar': client,
        })
        sidecar.ok('settings.set', scope='launcher', key='MetaURLOverride', value=base)
        sidecar.ok('settings.set', scope='launcher', key='DownloadGameFilesDuringInstanceCreation', value=True)
        update(ref, skip=True, source=str(mrpack('four')))
        assert marker.read_text() == 'four'
        assert sidecar.ok('instance.managed-pack.info', instance=ref)['versionName'] == 'four'
        sidecar.ok('settings.set', scope='launcher', key='DownloadGameFilesDuringInstanceCreation', value=False)
        assert len(sidecar.ok('instance.list')) == count
        print('PASS: managed pack file, URL, catalog, cancellation, format mismatch and stable identity')

        # Resolving a website must not bypass the shared Store chooser.
        request = sidecar.start('instance.import', source=mr, name='NoFormat')
        event = receive(request)['params']
        assert [item['id'] for item in event['choices']] == ['prism', 'vanilla-compatible'], event
        sidecar.call('launcher/respond', dict(interactionId=event['interactionId'], cancel=True))
        finish(request, 'NoFormat')

        def respond(request, value, complete=False):
            message = receive(request)
            assert message.get('method') == 'launcher/event', message
            event = message['params']
            context = event['context']
            assert context['type'] == 'restricted-downloads' and context['complete'] == complete, context
            assert context['algorithm'] == 'sha1' and context['files'][0]['hash'] == digest, context
            assert context['files'][0]['url'] == cf.replace('/files/', '/download/') + '11', context
            sidecar.call('launcher/respond', dict(interactionId=event['interactionId'], value=value, cancel=value is None))

        request = start(cf + '11', 'Cancelled')
        respond(request, None)
        finish(request, 'Cancelled')
        request = start(cf + '11', 'Verified')
        respond(request, str(local))  # Valid ZIP, wrong digest: must not advance.
        respond(request, str(restricted))
        respond(request, 'continue', complete=True)
        finish(request, 'Verified', 'restricted')
        assert not unexpected, unexpected
        assert {'/mr/project/fixture/version', '/mr/version/v1', '/cf/mods/search',
                '/cf/mods/42/files/10', '/cf/mods/42/files/11'} <= set(hits), hits
        print('PASS: local, HTTP, Modrinth, CurseForge, restricted input, cancellation and unsafe metadata')
    finally:
        server.shutdown()
        server.server_close()
        thread.join()
        if sidecar:
            sidecar.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='luna-api-import-') as temp:
        check(args.exe.resolve(), Path(temp))
