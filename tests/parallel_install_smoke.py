"""Exercise real concurrent downloads against a gated loopback mirror."""
import gzip
import hashlib
import io
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sys
import tempfile
import threading
import time
import zipfile

from api_sidecar_smoke import Sidecar


def archive(files):
    data = io.BytesIO()
    with zipfile.ZipFile(data, 'w') as z:
        for name, content in files.items():
            z.writestr(name, content)
    return data.getvalue()


def main(exe):
    jar = archive({'META-INF/MANIFEST.MF': 'Manifest-Version: 1.0\n'})
    config = '[General]\nInstanceType=OneSix\nname=Fixture\n'
    components = json.dumps(dict(formatVersion=1, components=[dict(uid='net.minecraft', version='1.20.1')]))
    pack = archive({'Wrapped/instance.cfg': config, 'Wrapped/mmc-pack.json': components})
    nbt = b'\x0a\x00\x00\x0a\x00\x04Data\x08\x00\x09LevelName\x00\x08Parallel\x00\x00'
    world = archive({'Parallel/level.dat': gzip.compress(nbt), 'Parallel/sentinel.txt': 'parallel'})
    started = {i: threading.Event() for i in range(100, 108)}
    release = {i: threading.Event() for i in started}

    class Mirror(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            parts = self.path.split('?')[0].strip('/').split('/')
            if parts[0] == 'payload':
                i = int(parts[1].split('.')[0])
                started[i].set()
                release[i].wait(40)
                data = {104: pack, 105: pack, 106: world}.get(i, jar)
            elif parts[0] == 'mods':
                i = int(parts[1])
                if len(parts) == 2:
                    obj = dict(data=dict(id=i, name=f'Fixture {i}', slug=f'fixture-{i}',
                                         classId={102: 12, 106: 17}.get(i, 6),
                                         links=dict(websiteUrl=f'{base}/mods/{i}')))
                else:
                    payload = world if i == 106 else jar
                    filename = 'fixture.zip' if i in (102, 106) else f'fixture-{100 if i == 103 else i}.jar'
                    version = dict(id=i+100, modId=i, fileDate='2025-01-01T00:00:00Z',
                                   displayName=filename, fileName=filename, fileLength=len(payload),
                                   downloadUrl=f'{base}/payload/{i}.jar', releaseType=1,
                                   gameVersions=['1.20.1', 'Forge'], dependencies=[],
                                   hashes=[dict(algo=1, value=hashlib.sha1(payload).hexdigest())])
                    obj = dict(data=[version], pagination=dict(index=0, resultCount=1, totalCount=1))
                data = json.dumps(obj).encode()
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            try:
                self.wfile.write(data)
            except ConnectionError:
                if parts[0] != 'payload' or i != 103:
                    raise

    server = ThreadingHTTPServer(('127.0.0.1', 0), Mirror)
    base = f'http://127.0.0.1:{server.server_port}'
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory(prefix='luna-parallel-') as temp:
        root = Path(temp)
        instance = root/'instances'/'fixture'
        (instance/'minecraft'/'mods').mkdir(parents=True)
        (instance/'instance.cfg').write_text(config)
        (instance/'mmc-pack.json').write_text(components)
        other = root/'instances'/'other'
        (other/'minecraft'/'mods').mkdir(parents=True)
        (other/'instance.cfg').write_text(config.replace('Fixture', 'Other'))
        (other/'mmc-pack.json').write_text(components)
        api = Sidecar(exe.resolve(), root)
        ids = {}

        def start(i):
            if i in (104, 105):
                op = 'instance.import'
                params = dict(source=f'{base}/payload/{i}.zip', name=f'Pack {i}', targetFormat='prism', downloadGameFiles=False)
            else:
                op = 'resource.install-with-dependencies' if i == 101 else 'resource.install-version'
                params = dict(provider='curseforge', instance='other' if i == 107 else 'fixture',
                              projectId=str(i), versionId=str(i+100),
                              kind={102: 'resourcepacks', 106: 'worlds'}.get(i, 'mods'), minecraftVersion='1.20.1',
                              replace=True)
            result = api.call('launcher/execute', dict(operation='neo.task.start',
                parameters=dict(operation=op, priority='high', parameters=params)))
            assert result['ok'], result
            ids[i] = result['data']['taskId']

        def status(i):
            return api.ok('neo.task.status', taskId=ids[i])

        def finish(i, expected='succeeded'):
            for _ in range(150):
                task = status(i)
                if task.get('finished'):
                    assert task['state'] == expected, task
                    return task
                time.sleep(.1)
            raise AssertionError(task)

        try:
            for key, value in dict(CurseForgeMirror=2, CurseForgeMirrorURL=base, DownloadBackend=0,
                                   MetaURLOverride=base, LocalServiceCache=False).items():
                api.ok('settings.set', scope='launcher', key=key, value=value)
            for i in (104, 105, 100, 101, 102):
                start(i)
                assert started[i].wait(10), (i, status(i))
            print('Two packs, two mods and a resource pack in flight', flush=True)
            original = ids[100]
            start(100)
            assert ids[100] == original, 'duplicate job was not coalesced'
            start(103)
            assert not started[103].wait(.6), 'same path raced'
            release[101].set()
            finish(101)
            release[102].set()
            finish(102)
            assert (instance/'minecraft/mods/fixture-101.jar').read_bytes() == jar
            assert (instance/'minecraft/resourcepacks/fixture.zip').read_bytes() == jar
            api.ok('neo.task.cancel', taskId=ids[103])
            finish(103, 'cancelled')
            assert not started[103].is_set()
            for i in (106, 107):
                start(i)
                assert started[i].wait(10), (i, status(i))
            release[107].set()
            finish(107)
            assert (other/'minecraft/mods/fixture-107.jar').read_bytes() == jar
            assert not (instance/'minecraft/mods/fixture-107.jar').exists()
            release[106].set()
            finish(106)
            assert list((instance/'minecraft/saves').glob('*/sentinel.txt'))
            print('World and second instance completed while packs and first mod remained active')
            release[100].set()
            finish(100)
            start(103)
            assert started[103].wait(10), status(103)
            api.ok('neo.task.cancel', taskId=ids[103])
            finish(103, 'cancelled')
            assert (instance/'minecraft/mods/fixture-100.jar').read_bytes() == jar
            assert not list((instance/'minecraft/mods/.index').glob('fixture-103*'))
            release[103].set()
            release[104].set()
            first = finish(104)
            release[105].set()
            second = finish(105)
            assert first['createdInstanceReference'] != second['createdInstanceReference']
            print('Independent completion, cancellation and path protection passed')
        finally:
            for event in release.values():
                event.set()
            api.close()
            server.shutdown()


if __name__ == '__main__':
    main(Path(sys.argv[1]))
