# SPDX-License-Identifier: MPL-2.0
"""Exercise instance.import through the real MCP bridge with loopback mirrors only.

python tests/api_import_sources.py --exe install-release/lunalauncher-cli.exe
"""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
from pathlib import Path
import tempfile
import threading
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
            self.wfile.write(body)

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
