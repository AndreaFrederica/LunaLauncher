# SPDX-License-Identifier: GPL-3.0-only
"""Exercise catalog cover installation through the real sidecar and importer.

pixi run python tests/modpack_icon_regression.py --exe install-neo-ui-api/lunalauncher-cli.exe

Uses an isolated profile and a local JS catalog on the same resource-provider
install branch as Modrinth/CurseForge. No external downloads or user data writes.
"""
import argparse
import base64
from collections import Counter
from contextlib import closing
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
from pathlib import Path
import struct
import tempfile
import threading
from urllib.parse import urlparse
import zipfile
import zlib

from api_sidecar_smoke import Sidecar


def png(rgb):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 16, 16, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress((b'\0' + bytes(rgb) * 16) * 16)) + chunk(b'IEND', b''))


def external_prism_icons(executable):
    # All three stores have an identical folder, display name and icon key.
    # Only the instance's real root can distinguish the two external covers.
    with tempfile.TemporaryDirectory(prefix='luna-prism-icons-') as folder:
        base = Path(folder).resolve()
        profile = base / 'data'
        colors = {'data': (200, 30, 30), 'alpha': (20, 175, 45), 'beta': (30, 50, 215)}
        key = 'same-cover'
        roots = {}
        for name, rgb in colors.items():
            root = base / name
            roots[name] = root / 'instances' / 'Same'
            roots[name].mkdir(parents=True)
            (roots[name] / 'instance.cfg').write_text(
                f'[General]\nInstanceType=OneSix\nname=Same\niconKey={key}\n', encoding='utf-8')
            (roots[name] / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
            (root / 'icons').mkdir()
            (root / 'icons' / f'{key}.png').write_bytes(png(rgb))
        client = Sidecar(executable, profile)
        try:
            expected = {}
            for name, rgb in colors.items():
                path = base / f'{name}.png'
                path.write_bytes(png(rgb))
                client.ok('instance.set-icon', instance='Same', path=str(path), name=f'expected-{name}.png')
                expected[name] = client.ok('instance.icon', instance='Same')['dataUrl']
            assert len(set(expected.values())) == len(colors)
            client.ok('instance.set-icon', instance='Same', icon=key)
            for name in ('alpha', 'beta'):
                client.ok('instance-store.add', id=name, name=name, path=str(roots[name].parent),
                          format='prism', enabled=True, writable=name != 'beta')
            rows = [row for row in client.ok('instance.list') if row['name'] == 'Same']
            assert len(rows) == len(colors), rows
            by_root = {Path(client.ok('instance.info', instance=row['id'])['root']).resolve(): row for row in rows}
            batch = {row['id']: row for row in client.ok('instance.icons')['icons']}
            for name, root in roots.items():
                row = by_root[root]
                single = client.ok('instance.icon', instance=row['reference'])
                assert single['icon'] == row['icon'] == key, row
                assert single['reference'] == batch[row['id']]['reference'] == row['reference'], row
                assert single['dataUrl'] == batch[row['id']]['dataUrl'] == expected[name], name
            # A keyed image shipped in an exported instance overrides its store.
            local = roots['alpha'] / f'{key}.png'
            local.write_bytes(png(colors['beta']))
            assert client.ok('instance.icon', instance=by_root[roots['alpha']]['id'])['dataUrl'] == expected['beta']
            compact = client.ok('instance.icons', compact=True)
            by_id = {row['id']: row['imageIndex'] for row in compact['icons']}
            indices = {name: by_id[by_root[root]['id']] for name, root in roots.items()}
            assert indices['alpha'] == indices['beta'] != indices['data']
            assert len(compact['images']) == 2
            assert compact['images'][indices['alpha']] == expected['beta']
            assert compact['images'][indices['data']] == expected['data']
            local.unlink()
            # An invalid external image must not borrow another external store's icon.
            image = base / 'alpha/icons' / f'{key}.png'
            image.write_bytes(b'not an image')
            assert client.ok('instance.icon', instance=by_root[roots['alpha']]['id'])['dataUrl'] == expected['data']
            assert client.ok('instance.icon', instance=by_root[roots['beta']]['id'])['dataUrl'] == expected['beta']
            assert (profile / 'icons' / f'{key}.png').read_bytes() == png(colors['data'])
            print('PASS: external Prism icons stay local to the owning instance store')
        finally:
            client.close()


def custom_prism_root(executable):
    with tempfile.TemporaryDirectory(prefix='luna-custom-prism-') as folder:
        base = Path(folder).resolve()
        profile, prism = base / 'Luna', base / 'External Prism'
        store = prism / 'Library' / 'Custom Packs'
        icons = prism / 'Artwork' / 'Custom Icons'
        key = 'external-only-cover'
        uuid = '7b0a197127684d66abe513c8ec5f9ac1'
        ref = 'uuid:' + uuid
        cover = png((23, 145, 201))

        def fixture(path, icon, identity=''):
            path.mkdir(parents=True)
            (path / 'instance.cfg').write_text(
                f'[General]\nInstanceType=OneSix\nname={path.name}\niconKey={icon}\n{identity}', encoding='utf-8')
            (path / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}', encoding='utf-8')

        fixture(profile / 'instances' / 'Control', 'control')
        (profile / 'icons').mkdir()
        (profile / 'icons' / 'control.png').write_bytes(cover)
        fixture(store / 'External Pack', key, f'uuid={uuid}\n')
        icons.mkdir(parents=True)
        (icons / f'{key}.png').write_bytes(cover)
        # Plausible defaults must not win over the explicitly configured paths.
        fixture(prism / 'instances' / 'Wrong Pack', key)
        (prism / 'icons').mkdir()
        (prism / 'icons' / f'{key}.png').write_bytes(png((210, 45, 25)))
        (prism / 'prismlauncher.cfg').write_text(
            '[General]\nInstanceDir=Library/Custom Packs\nIconsDir=Artwork/Custom Icons\n', encoding='utf-8')
        (prism / 'external-only.marker').write_bytes(b'not for migration')

        def snapshot():
            return {p.relative_to(prism): p.read_bytes() for p in prism.rglob('*') if p.is_file()}

        def check_store(stores):
            entry, = [s for s in stores if s['id'] == 'custom-prism']
            assert Path(entry['path']).resolve() == store, entry
            assert Path(entry['dataRoot']).resolve() == prism, entry
            assert Path(entry['iconsRoot']).resolve() == icons, entry
            assert Path(entry['configPath']).resolve() == prism / 'prismlauncher.cfg', entry
            assert not entry['writable'], entry

        before = snapshot()
        for restart in (False, True):
            with closing(Sidecar(executable, profile)) as client:
                if not restart:
                    added = client.ok('instance-store.add', id='custom-prism', name='Custom Prism',
                                      path=str(prism), format='prism', enabled=True, writable=False)
                    check_store(added['stores'])
                    updated = client.ok('instance-store.update', id='custom-prism', name='Renamed',
                                        path=str(store), format='prism', enabled=True)
                    check_store(updated['stores'])
                # Reopen using only Luna's profile; never supply the Prism root again.
                check_store(client.ok('instance-store.list')['stores'])
                location = client.ok('startup.data-location')
                check_store(location['instanceStores'])
                assert Path(location['current']).resolve() == profile, location
                status = client.ok('startup.status')
                assert Path(status['dataRoot']).resolve() == profile, status
                assert all(Path(m['source']).resolve() != prism for m in status['migrations']), status
                rows = client.ok('instance.list')
                assert not any(row['name'] == 'Wrong Pack' for row in rows), rows
                pack, = [row for row in rows if row['name'] == 'External Pack']
                assert pack['reference'] == ref, pack
                info = client.ok('instance.info', instance=ref)
                assert Path(info['root']).resolve() == store / 'External Pack', info
                expected = client.ok('instance.icon', instance='Control')['dataUrl']
                icon = client.ok('instance.icon', instance=ref)
                assert icon['icon'] == key and icon['dataUrl'] == expected, icon['icon']
            # Check after EOF as well: shutdown must not flush into the source.
            assert snapshot() == before, 'Read-only Prism profile was modified'
            for name in ('External Pack', 'Wrong Pack', f'{key}.png', 'external-only.marker'):
                assert not any(profile.rglob(name)), f'Unexpected migration into Luna: {name}'
        print('PASS: custom Prism store and icons remain linked across restart without migration')


def main(executable):
    external_prism_icons(executable)
    custom_prism_root(executable)
    covers = {'green': png((24, 180, 75)), 'blue': png((40, 65, 215))}
    bundled = png((240, 60, 40))
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, 'w') as pack:
        pack.writestr('instance.cfg', '[General]\nInstanceType=OneSix\nname=Bundled fixture\niconKey=bundled\n')
        pack.writestr('mmc-pack.json', '{"formatVersion":1,"components":[]}')
        pack.writestr('bundled.png', bundled)
        pack.writestr('minecraft/config/marker.txt', 'pack contents preserved')
    requests = Counter()
    slow_started, release = threading.Event(), threading.Event()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            path = urlparse(self.path).path
            requests[path] += 1
            status, content_type = 200, 'application/json'
            if path.startswith('/project/'):
                project = path.rsplit('/', 1)[-1]
                body = json.dumps({'addonId': project, 'name': 'Catalog ' + project,
                                   'logoUrl': '' if project == 'missing' else base + '/cover/' + project}).encode()
            elif path.startswith('/versions/'):
                body = json.dumps({'data': [{'versionId': '1', 'version': '1',
                                    'downloadUrl': base + '/pack.zip', 'fileName': 'pack.zip'}]}).encode()
            elif path == '/pack.zip':
                content_type, body = 'application/zip', archive.getvalue()
            elif path.startswith('/cover/'):
                name = path.rsplit('/', 1)[-1]
                if name == 'slow':
                    slow_started.set()
                    release.wait(20)
                content_type, body = 'image/png', covers.get(name, b'not an image')
                if name == 'unavailable':
                    status = 404
            else:
                status, body = 404, b'not found'
            self.send_response(status)
            self.send_header('Content-Type', content_type)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            try:
                self.wfile.write(body)
            except (ConnectionError, OSError):
                pass

    server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    server.daemon_threads = True
    base = f'http://127.0.0.1:{server.server_port}'
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        with tempfile.TemporaryDirectory(prefix='luna-pack-cover-') as folder:
            root = Path(folder)
            (root / 'jsapi').mkdir()
            (root / 'jsapi/cover-fixture.js').write_text('var base = ' + json.dumps(base) + ''';
var api = {
    metadata: {id: 'cover-fixture', displayName: 'Cover fixture', version: '1',
               provider: 'MODRINTH', supportedTypes: [4], enabled: true},
    getInfoURL(id) { return base + '/project/' + id; },
    getVersionsURL(args) { return base + '/versions/' + args.addonId; },
    loadIndexedPack(obj) { return obj; },
    loadExtraPackInfo(pack, obj) { return {}; },
    loadIndexedPackVersion(obj) { return obj; },
    documentToArray(doc) { return doc.data; },
    getSortingMethods() { return []; }
};
''', encoding='utf-8')
            reference = root / 'instances/reference'
            reference.mkdir(parents=True)
            (reference / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Reference\n')
            (reference / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
            sidecar = Sidecar(executable, root)
            try:
                expected = {}
                for name, data in {**covers, 'bundled': bundled}.items():
                    path = root / (name + '.png')
                    path.write_bytes(data)
                    sidecar.ok('instance.set-icon', instance='reference', path=str(path), name='reference-' + name + '.png')
                    expected[name] = sidecar.ok('instance.icon', instance='reference')['dataUrl']

                store = next(entry['id'] for entry in sidecar.ok('instance-store.list')['stores']
                             if Path(entry['path']).resolve() == (root / 'instances').resolve())

                def install(project, **params):
                    result = sidecar.ok('modpack.install', provider='js:cover-fixture', targetStoreId=store, projectId=project, versionId='1', **params)
                    assert result['installed'] and len(result['instances']) == 1, result
                    instance = result['instances'][0]
                    icon = sidecar.ok('instance.icon', instance=instance)
                    cfg = (root / 'instances' / instance / 'instance.cfg').read_text(encoding='utf-8')
                    assert 'iconKey=' + icon['icon'] in cfg, cfg
                    assert (root / 'instances' / instance / 'minecraft/config/marker.txt').read_text() == 'pack contents preserved'
                    return instance, icon, result

                first, green, result = install('green')
                assert green['dataUrl'] == expected['green'], 'Catalog cover did not replace the archive/provider fallback'
                assert not result['warnings'], result
                assert first == 'Catalog green', first
                assert (root / 'icons' / (green['icon'] + '.png')).is_file()
                second, blue, _ = install('blue')
                assert blue['dataUrl'] == expected['blue'] and blue['icon'] != green['icon']
                assert sidecar.ok('instance.icon', instance=first) == green, 'Another pack overwrote the first cover'
                _, repeat, _ = install('green', name='Second green copy')
                assert repeat['dataUrl'] == green['dataUrl'] and repeat['reference'] != green['reference']
                print('PASS: catalog cover overrides bundled icon, persists to disk, and survives repeated installs')

                count = requests['/cover/green']
                _, custom, _ = install('green', name='Custom icon', icon='reference-blue')
                assert custom['icon'] == 'reference-blue' and custom['dataUrl'] == expected['blue']
                assert requests['/cover/green'] == count, 'Explicit icons must skip cover downloads'
                for project in ('missing', 'invalid', 'unavailable'):
                    _, icon, result = install(project)
                    assert icon['dataUrl'] == expected['bundled'], (project, icon['icon'])
                    assert bool(result['warnings']) == (project != 'missing'), result
                print('PASS: explicit icon preserved; absent, invalid and unavailable covers keep the bundled fallback')

                before = sidecar.ok('instance.list')
                count = requests['/pack.zip']
                request_id = sidecar.start('modpack.install', provider='js:cover-fixture', targetStoreId=store, projectId='slow', versionId='1')
                assert slow_started.wait(10), 'Cover download did not start'
                assert sidecar.ok('task.cancel')['cancelled']
                assert not sidecar.response(request_id, timeout=10)['result']['ok']
                release.set()
                assert requests['/pack.zip'] == count, 'Cancellation still started the archive installation'
                assert sidecar.ok('instance.list') == before
                print('PASS: cancellation during cover download does not create an instance')

                sidecar.close()
                sidecar = Sidecar(executable, root)
                assert sidecar.ok('instance.icon', instance=first) == green
                assert sidecar.ok('instance.icon', instance=second) == blue
                assert base64.b64decode(green['dataUrl'].split(',', 1)[1]).startswith(b'\x89PNG')
                print('PASS: restarted sidecar returns the exact same covers without a catalog lookup')
            finally:
                release.set()
                sidecar.close()
    finally:
        release.set()
        server.shutdown()
        server.server_close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=lambda p: Path(p).resolve(), required=True)
    main(parser.parse_args().exe)
