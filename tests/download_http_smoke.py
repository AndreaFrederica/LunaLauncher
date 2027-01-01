# SPDX-License-Identifier: GPL-3.0-only
"""Exercise NativeAOT HTTP ABI and the deployed CLI against loopback fixtures only."""
import argparse
import ctypes as c
import gzip
import json
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from api_sidecar_smoke import Sidecar

DATA = bytes(range(256)) * 4097
ETAG = '"fixture"'


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.requests.append((self.path, self.headers))
        status, body = 200, DATA
        if 'slow' in self.path:
            if 'body' in self.path:
                self.send_response(200)
                self.send_header('Content-Length', '100')
                self.end_headers()
                self.wfile.write(b'a')
            self.server.started.set()
            self.server.done.wait(30)
            return
        if self.path == '/redirect':
            self.send_response(302)
            self.send_header('Location', self.server.target)
            self.end_headers()
            return
        if self.path == '/limit':
            status, body = 429, b''
        elif self.path.startswith('/search'):
            body = b'{"hits":[],"offset":0,"limit":25,"total_hits":0}'
        elif self.path == '/index.json':
            body = json.dumps(dict(formatVersion=1, packages=[
                dict(uid=uid, name=uid) for uid in ('neo.http', 'neo.slow', 'neo.slow-body')
            ])).encode()
        elif self.path.endswith('index.json'):
            body = json.dumps(dict(formatVersion=1, uid='neo.http', name='Test', versions=[
                dict(version='1.2', type='release', recommended=True, releaseTime='2024-08-08T00:00:00Z', requires=[])
            ])).encode()
        if self.headers.get('If-None-Match') == ETAG:
            status, body = 304, b''
        self.send_response(status)
        if status == 429:
            self.send_header('Retry-After', '2')
        if self.path == '/gzip':
            body = gzip.compress(body)
            self.send_header('Content-Encoding', 'gzip')
        self.send_header('ETag', ETAG)
        self.send_header('Cache-Control', 'max-age=0')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def native(path, server, target):
    dll = c.CDLL(str(path))
    dll.luna_http_start.argtypes = [c.c_char_p]
    dll.luna_http_read.argtypes = [c.c_int, c.c_void_p, c.c_int, c.POINTER(c.c_void_p)]
    dll.luna_http_release.restype = dll.luna_free_string.restype = None
    dll.luna_free_string.argtypes = [c.c_void_p]
    assert dll.luna_download_init() == 0

    def get(route, headers=None, cancel=False, follow=True):
        spec = dict(url=server.base + route, headers=headers or {}, gateway=route.startswith('/cache/'),
                    timeout=350 if 'slow' in route else 5000)
        if not follow:
            spec['followRedirects'] = False
        handle = dll.luna_http_start(json.dumps(spec).encode())
        assert handle > 0
        buffer, ptr = c.create_string_buffer(65536), c.c_void_p()
        meta, body = {}, bytearray()
        deadline = time.monotonic() + 8
        try:
            if cancel:
                assert server.started.wait(3)
                dll.luna_http_release(handle)
                assert dll.luna_http_read(handle, buffer, len(buffer), c.byref(ptr)) == -3
                return
            while time.monotonic() < deadline:
                n = dll.luna_http_read(handle, buffer, len(buffer), c.byref(ptr))
                if n == -4:
                    meta = json.loads(c.string_at(ptr))
                    dll.luna_free_string(ptr)
                elif n < 0:
                    assert n == (-2 if 'slow' in route else -1), (route, n)
                    return meta, body
                elif n:
                    assert meta
                    body.extend(buffer.raw[:n])
                else:
                    time.sleep(.005)
            raise AssertionError(route)
        finally:
            dll.luna_http_release(handle)

    try:
        meta, body = get('/binary', {'X-Test': 'one'})
        assert body == DATA and meta['headers']['ETag'] == ETAG and server.requests[-1][1]['X-Test'] == 'one'
        assert get('/cache/local')[1] == DATA
        assert get('/gzip')[1] == DATA
        assert get('/conditional', {'If-None-Match': ETAG})[0]['status'] == 304
        meta, _ = get('/limit')
        assert meta['status'] == 429 and meta['headers']['Retry-After'] == '2'
        server.target = target.base + '/binary'
        before = len(target.requests)
        meta, body = get('/redirect', follow=False)
        assert meta['status'] == 302 and meta['headers']['Location'] == server.target
        assert not body and len(target.requests) == before
        meta, body = get('/redirect', {'X-Test': 'origin-only'})
        assert meta['url'] == server.target and body == DATA and 'X-Test' not in target.requests[-1][1]
        get('/slow')
        assert get('/slow-body')[1] == b'a'
        server.started.clear()
        get('/slow', cancel=True)
        assert get('/binary')[1] == DATA
        print('Native HTTP: binary, gzip, validators, 429, redirects, two stalls, cancel, recovery OK')
    finally:
        dll.luna_download_shutdown()


def cli(exe, root, server):
    def start(profile, gateway=False):
        profile.mkdir(exist_ok=True)
        (profile / 'lunalauncher.cfg').write_text(
            '[General]\nDownloadBackend=2\nLunaDownloadFallbackToQt=false\nNetworkRetryLimit=0\n'
            f'RequestTimeout=3\nLocalServiceCache={str(gateway).lower()}\nMetaURLOverride={server.base}/\n'
            f'ModrinthMirror=2\nModrinthMirrorURL={server.base}\nMcModSearchEnabled=false\n', encoding='utf-8')
        client = Sidecar(exe, profile)
        client.call('initialize')
        client.send('notifications/initialized', notification=True)
        return client

    def routes():
        diag = client.ok('download.diagnostics')
        assert diag['nativeHttp'], diag
        return {(r['engine'], r['route']) for r in diag['routes']}

    def versions():
        result = client.ok('component.versions', uid='neo.http')
        assert result['versions'][0]['version'] == '1.2', result

    profile = root / 'direct'
    client = start(profile)
    try:
        versions()
        assert ('.NET', 'metadata') in routes(), routes()
        def buffered():
            return sum(r['count'] for r in client.ok('download.diagnostics')['routes']
                       if r['engine'] == '.NET' and r['route'] == 'buffered')
        log = profile / 'logs' / 'downloads.jsonl'
        assert not log.exists()
        client.ok('settings.set', scope='launcher', key='DownloadDiagnostics', value=True)
        before = buffered()
        result = client.ok('resource.search', provider='modrinth', kind='mods', query='fixture')
        assert result['projects'] == [] and buffered() > before, routes()
        assert any(path.startswith('/search') for path, _ in server.requests)
        snapshot = log.read_bytes()
        entries = [json.loads(line) for line in snapshot.splitlines()]
        assert any(e['event'] == 'start' and e['engine'] == '.NET' and e['modrinthMirror'] == 2 for e in entries), entries
        assert any(e.get('http') == 200 and 'elapsedMs' in e for e in entries), entries
        assert b'fixture' not in snapshot and b'?' not in snapshot
        client.ok('settings.set', scope='launcher', key='DownloadDiagnostics', value=False)
        server.started.clear()
        rid = client.start('component.versions', uid='neo.slow')
        assert server.started.wait(5)
        assert client.call('ping') == {}
        client.send('notifications/cancelled', {'requestId': rid}, notification=True)
        assert log.read_bytes() == snapshot
        assert not client.response(rid, timeout=2)['result']['ok']
        rid = client.start('component.versions', uid='neo.slow-body')
        assert not client.response(rid, timeout=15)['result']['ok']
        assert ('.NET', 'stall') in routes() and ('Qt', 'metadata') not in routes(), routes()
        assert client.call('ping') == {}
        print('CLI: metadata, search, cancellation, body stall and ping OK', routes())
    finally:
        client.close()

    server.requests.clear()
    client = start(profile)
    try:
        versions()
        assert any(h.get('If-None-Match') == ETAG for _, h in server.requests), 'Missing If-None-Match'
        print('CLI: persisted ETag and HTTP 304 OK')
    finally:
        client.close()

    client = start(root / 'gateway', True)
    try:
        versions()
        assert ('.NET', 'gateway') in routes(), routes()
        print('CLI: local gateway OK', routes())
    finally:
        client.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path)
    parser.add_argument('--dll', type=Path)
    args = parser.parse_args()
    assert args.exe or args.dll
    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server, ThreadingHTTPServer(('127.0.0.1', 0), Handler) as target:
        for s in (server, target):
            s.base = f'http://127.0.0.1:{s.server_port}'
            s.requests, s.started, s.done = [], threading.Event(), threading.Event()
            threading.Thread(target=s.serve_forever, daemon=True).start()
        try:
            if args.dll:
                native(args.dll.resolve(), server, target)
            if args.exe:
                with tempfile.TemporaryDirectory(prefix='luna-http-') as root:
                    cli(args.exe.resolve(), Path(root), server)
        finally:
            for s in (server, target):
                s.done.set()
                s.shutdown()


if __name__ == '__main__':
    main()
