# SPDX-License-Identifier: GPL-3.0-only
"""Windows download routing smoke test. Supply a deployed CLI, not a user's profile."""
import argparse
import json
import shutil
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from api_sidecar_smoke import Sidecar


DATA = b'Luna diagnostic fixture\n' * 8192


class Fixture(BaseHTTPRequestHandler):
    def do_GET(self):
        body = b'{"hits":[],"offset":0,"limit":25,"total_hits":0}' if self.path.startswith('/search') else DATA
        self.send_response(200)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def download_fixture(client, profile, url):
    stores = client.ok('instance-store.list')['stores']
    store = next(s for s in stores if Path(s['path']).resolve() == (profile / 'instances').resolve())
    instance = client.ok('instance.create', type='server', name='Transfer QA', targetStoreId=store['id'],
                         executable='java', arguments=['-jar', 'fixture.jar'])
    result = client.ok('server.distribution.install', instance=instance['id'], fileName='fixture.jar', url=url)
    dest = Path(result['path']).resolve()
    assert dest.is_relative_to(profile.resolve()) and dest.read_bytes() == DATA


def check(exe, profile, url, backend, engine, route):
    profile.mkdir()
    fallback = 'true' if route == '.NET-load' else 'false'
    (profile / 'lunalauncher.cfg').write_text(
        f'[General]\nDownloadBackend={backend}\nLunaDownloadFallbackToQt={fallback}\n'
        f'ModrinthMirror=2\nModrinthMirrorURL={url.rsplit("/", 1)[0]}\nMcModSearchEnabled=false\n', encoding='utf-8')
    client = Sidecar(exe, profile)
    try:
        client.call('initialize')
        client.send('notifications/initialized', notification=True)
        before = client.ok('download.diagnostics')
        assert before['configuredBackend'] == backend, before
        download_fixture(client, profile, url)
        after = client.ok('download.diagnostics')
        print(engine, route, after, flush=True)

        def count(snapshot):
            return sum(item['count'] for item in snapshot['routes']
                       if item['engine'] == engine and item['route'] == route)

        assert count(after) > count(before), (before, after)
        assert after['nativeLoaded'] == (engine == '.NET')
        assert after['nativeLoadFailed'] == (route == '.NET-load')
        assert 'private-fixture' not in json.dumps(after)
        search_route = '.NET-load' if route == '.NET-load' else 'buffered'
        def searches(snapshot):
            return sum(item['count'] for item in snapshot['routes']
                       if item['engine'] == engine and item['route'] == search_route)
        assert client.ok('resource.search', provider='modrinth', kind='mods', query='fixture')['projects'] == []
        final = client.ok('download.diagnostics')
        assert searches(final) > searches(after), (after, final)
        print('Search:', engine, search_route, flush=True)
    finally:
        client.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    exe = parser.parse_args().exe.resolve()
    assert (exe.parent / 'Luna.Download.dll').is_file()
    with tempfile.TemporaryDirectory(prefix='luna-transfer-') as tmp, ThreadingHTTPServer(('127.0.0.1', 0), Fixture) as server:
        root = Path(tmp)
        url = f'http://127.0.0.1:{server.server_port}/fixture.jar?source=private-fixture'
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            check(exe, root / 'native', url, 2, '.NET', 'batch')
            check(exe, root / 'qt', url, 0, 'Qt', 'file')
            # Only copy runtime files into the negative fixture, never launcher data.
            isolated = root / 'no-native'
            isolated.mkdir()
            for path in exe.parent.iterdir():
                if path.is_file() and path.name.lower() != 'luna.download.dll' and path.suffix.lower() in ('.dll', '.exe'):
                    shutil.copy2(path, isolated)
            for directory in ('platforms', 'tls', 'imageformats'):
                if (exe.parent / directory).is_dir():
                    shutil.copytree(exe.parent / directory, isolated / directory)
            check(isolated / exe.name, root / 'fallback', url, 2, 'Qt', '.NET-load')
        finally:
            server.shutdown()


if __name__ == '__main__':
    main()
