# SPDX-License-Identifier: GPL-3.0-only
"""Exercise segmented Neo progress and cross-instance resource reuse with a local mrpack."""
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

DATA = hashlib.shake_256(b'adaptive ranges').digest(16 * 1024 * 1024)
DIGEST = hashlib.sha512(DATA).hexdigest()


class Ranges(BaseHTTPRequestHandler):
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
        for pos in range(start, end + 1, 65536):
            try:
                self.wfile.write(DATA[pos:min(pos + 65536, end + 1)])
            except (ConnectionResetError, ConnectionAbortedError, BrokenPipeError):
                return  # The original stream stops at its shortened boundary.
            time.sleep(.01 if start else .07)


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
        for index in range(3):
            server.requests = []
            observed = False
            peak = previous = 0
            task = client.call('launcher/execute', dict(operation='neo.task.start', parameters=dict(
                operation='instance.import', parameters=dict(source=str(pack), name=f'Test{index}',
                targetStoreId=store['id'], copyTemplateDir=False, downloadGameFiles=False))))['data']
            deadline = time.monotonic() + 40
            while not task['finished']:
                assert time.monotonic() < deadline
                if prompt := task.get('interaction'):
                    assert prompt['context']['type'] == 'untrusted-pack'
                    client.ok('neo.task.respond', taskId=task['taskId'], interactionId=prompt['interactionId'], value=1)
                for row in task.get('children', []):
                    parts = row.get('transfer', {}).get('segments', [])
                    if len(parts) > 1:
                        cursor = 0
                        for start, length, received in parts:
                            assert start == cursor and 0 <= received <= length
                            cursor += length
                        assert cursor == len(DATA)
                        received = sum(p[2] for p in parts)
                        assert previous <= received <= len(DATA)
                        previous = received
                        peak = max(peak, len(parts))
                        observed |= len({part[2] for part in parts}) > 1
                time.sleep(.05)
                task = client.ok('neo.task.status', taskId=task['taskId'])
            assert task['state'] == 'succeeded', task
            assert bool(server.requests) == (index != 1), server.requests
            if index == 0:
                assert observed, 'Missing independent segment progress'
                assert peak > 4, (peak, server.requests)
                assert any(r and 0 < int(r[6:].split('-')[0]) < len(DATA) // 4
                           for r in server.requests), server.requests
            target = root / 'instances' / task['createdInstanceId'] / 'minecraft' / entry['path']
            assert target.read_bytes() == DATA
            target.write_bytes(b'local change')
            cached = next((root / 'central').rglob(DIGEST))
            assert cached.read_bytes() == DATA
            if index == 1:
                cached.write_bytes(b'corrupt')
            print(index, len(server.requests), observed, peak, server.requests)
    finally:
        client.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', required=True, type=Path)
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(('127.0.0.1', 0), Ranges) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            run(parser.parse_args().exe.resolve(), Path(tmp), server)
        finally:
            server.shutdown()
