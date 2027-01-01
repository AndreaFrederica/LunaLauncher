# SPDX-License-Identifier: GPL-3.0-only
"""Interrupt the last 512 KiB of a 4 MiB modpack resource and verify its exact retry range."""
import argparse
import hashlib
import json
import tempfile
import threading
import time
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from api_sidecar_smoke import Sidecar

DATA = hashlib.shake_256(b'adaptive ranges').digest(4 * 1024 * 1024)
DIGEST = hashlib.sha512(DATA).hexdigest()


class Ranges(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def handle(self):
        try:
            super().handle()
        except (ConnectionAbortedError, ConnectionResetError):
            pass  # Reconnecting clients deliberately abandon slow responses.

    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.requests.append(self.headers.get('Range'))
        start, end = 0, len(DATA) - 1
        if 'Range' in self.headers:
            first, last = self.headers['Range'][6:].split('-')
            start = int(first)
            if last:
                end = int(last)
            self.send_response(206)
            self.send_header('Content-Range', f'bytes {start}-{end}/{len(DATA)}')
        else:
            self.send_response(200)
        self.send_header('Accept-Ranges', 'bytes')
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        if end == len(DATA) - 1 and not self.server.interrupted:
            self.server.interrupted = True
            self.wfile.write(DATA[start:start + 524288])
            time.sleep(.6)
            self.close_connection = True
            return
        self.wfile.write(DATA[start:end + 1])


def run(exe, root, server):
    (root / 'lunalauncher.cfg').write_text('[General]\nDownloadBackend=2\nLunaDownloadChunkLimit=4\n'
                                          'SharedResourceLibrary=true\nCentralModsDir=central\n')
    pack = root / 'test.mrpack'
    entry = dict(path='resourcepacks/test.zip', hashes=dict(sha512=DIGEST), fileSize=len(DATA),
                 downloads=[f'http://127.0.0.1:{server.server_port}/test.zip'])
    with zipfile.ZipFile(pack, 'w') as archive:
        archive.writestr('modrinth.index.json', json.dumps(dict(formatVersion=1, game='minecraft',
                         versionId='test', name='Test', dependencies=dict(minecraft='1.20.1'), files=[entry])))
    client = Sidecar(exe, root)
    try:
        client.call('initialize')
        client.send('notifications/initialized', notification=True)
        store = next(s for s in client.ok('instance-store.list')['stores']
                     if Path(s['path']).resolve() == (root / 'instances').resolve())
        server.interrupted = False
        server.requests = []
        task = client.call('launcher/execute', dict(operation='neo.task.start', parameters=dict(
            operation='instance.import', parameters=dict(source=str(pack), name='Test',
            targetStoreId=store['id'], copyTemplateDir=False, downloadGameFiles=False))))['data']
        deadline = time.monotonic() + 40
        while not task['finished']:
            assert time.monotonic() < deadline
            if prompt := task.get('interaction'):
                assert prompt['context']['type'] == 'untrusted-pack'
                client.ok('neo.task.respond', taskId=task['taskId'], interactionId=prompt['interactionId'], value=1)
            time.sleep(.05)
            task = client.ok('neo.task.status', taskId=task['taskId'])
        assert task['state'] == 'succeeded', task
        print(server.requests)
        assert server.requests.count('bytes=0-0') == 2
        assert len(server.requests) == 7 and server.requests[-1] == 'bytes=3670016-4194303'
        target = root / 'instances' / task['createdInstanceId'] / 'minecraft' / entry['path']
        assert target.read_bytes() == DATA
        # The independent translation refresh can still be writing its own file.
        leftovers = [p.relative_to(root) for p in root.rglob('*.luna-part*')
                     if not p.is_relative_to(root / 'translations')]
        assert not leftovers, leftovers
    finally:
        client.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', required=True, type=Path)
    ThreadingHTTPServer.request_queue_size = 64
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(('127.0.0.1', 0), Ranges) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            run(parser.parse_args().exe.resolve(), Path(tmp), server)
        finally:
            server.shutdown()
