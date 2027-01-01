# SPDX-License-Identifier: GPL-3.0-only
"""Exercise native retry exhaustion against a local HTTP failure."""
import argparse
import hashlib
import json
import zipfile
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from api_sidecar_smoke import Sidecar


class Failure(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        self.server.paths.append(self.path)
        self.server.requests.append((self.path, self.headers.get('Range'), self.headers.get('User-Agent')))
        if self.path.startswith('/good2') and self.headers.get('Range'):
            self.send_error(416)
            return
        if self.path.startswith('/good'):
            body = self.path.encode()
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_error(503)

    def log_message(self, *args):
        pass


def check(exe, root, url, enabled, direct=False):
    root.mkdir()
    config = '[General]\nDownloadBackend=2\nNetworkRetryLimit=2\nRequestTimeout=5\n'
    if direct:
        config += 'LunaDownloadSkipRangeProbe=true\nLunaDownloadSingleSmallFiles=true\n'
    if enabled:
        config += 'LunaDownloadFallbackToQt=true\n'
    (root / 'lunalauncher.cfg').write_text(config)
    client = Sidecar(exe, root)
    try:
        client.call('initialize')
        client.send('notifications/initialized', notification=True)
        stores = client.ok('instance-store.list')['stores']
        store = next(s for s in stores if Path(s['path']).resolve() == (root / 'instances').resolve())
        pack = root / 'mixed.mrpack'
        files = []
        for name in ['fixture', 'good1', 'good2%2Bmod?q=a%20b+c']:
            data = ('/' + name).encode()
            files.append(dict(path=f'mods/{name.split("?")[0]}.jar', fileSize=len(data),
                              hashes=dict(sha512=hashlib.sha512(data).hexdigest()),
                              downloads=[url.rsplit('/', 1)[0] + '/' + name]))
        with zipfile.ZipFile(pack, 'w') as archive:
            archive.writestr('modrinth.index.json', json.dumps(dict(formatVersion=1, game='minecraft',
                             versionId='test', name='Retry', dependencies=dict(minecraft='1.20.1'), files=files)))
        request = client.start('instance.import', source=str(pack), name='Retry', targetStoreId=store['id'],
                               copyTemplateDir=False, downloadGameFiles=False)
        message = client.receive(lambda m: m.get('id') == request or (
            m.get('method') == 'launcher/event' and m['params'].get('kind') == 'input'))
        if 'params' in message:
            prompt = message['params']
            assert prompt['context']['type'] == 'untrusted-pack'
            client.call('launcher/respond', dict(interactionId=prompt['interactionId'], value=1))
            message = client.response(request, timeout=90)

        assert not message['result']['ok']
        routes = client.ok('download.diagnostics')['routes']
        print(enabled, routes, flush=True)
        def count(engine, route):
            return sum(r['count'] for r in routes if r['engine'] == engine and r['route'] == route)
        assert count('.NET', 'batch') >= 1
        assert count('.NET', 'file') == 2
        assert count('Qt', '.NET-batch') == int(enabled)
    finally:
        client.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    exe = parser.parse_args().exe.resolve()
    ThreadingHTTPServer.request_queue_size = 64
    with ThreadingHTTPServer(('127.0.0.1', 0), Failure) as server, tempfile.TemporaryDirectory() as tmp:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        for enabled, direct in ((False, False), (True, False), (False, True)):
            server.requests = []
            server.paths = []
            check(exe, Path(tmp) / f'{enabled}-{direct}', f'http://127.0.0.1:{server.server_port}/fixture.jar', enabled, direct)
            print(server.paths)
            for path in ('/good1', '/good2%2Bmod?q=a%20b+c'):
                requests = [(r, ua) for url, r, ua in server.requests if url == path]
                assert requests and all(ua for _, ua in requests), requests
                if direct:
                    assert len(requests) == 1 and requests[0][0] is None, requests
                elif path == '/good1':
                    # This server ignores Range and returns the whole body with the probe.
                    assert [r for r, _ in requests] == ['bytes=0-0'], requests
                else:
                    assert [r for r, _ in requests] == ['bytes=0-0', None], requests
            agents = {ua for _, _, ua in server.requests}
            assert len(agents) == 1 and None not in agents, agents
        server.shutdown()
