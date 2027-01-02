# SPDX-License-Identifier: GPL-3.0-only
"""Hold mod lookups at local mirrors while reading the real MCP task snapshots."""
import argparse
import json
import os
import tempfile
import threading
import time
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest.mock import patch

from api_sidecar_smoke import Sidecar


def check(exe):
    gate = threading.Event()
    parallel = threading.Event()
    lock = threading.Lock()
    active = peak = 0

    fingerprints = []

    class Mirror(BaseHTTPRequestHandler):
        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            nonlocal active, peak
            with lock:
                active += 1
                peak = max(peak, active)
                if active >= 2:
                    parallel.set()
            gate.wait(15)
            with lock:
                active -= 1
            if 'hashes' in body:
                self.reply({h: {'project_id': 'fixture1'} for h in body['hashes'][:-1]})
            elif 'fingerprints' in body:
                fingerprints.extend(body['fingerprints'])
                self.reply({'data': {'exactMatches': [{'id': 42, 'file': {'fileFingerprint': f}}
                                                      for f in body['fingerprints']]}})
            else:
                self.reply({'data': [{'id': 42, 'categories': [{'slug': 'magic'}]}]})

        def do_GET(self):
            self.reply([{'id': 'fixture1', 'categories': ['technology']}])

        def reply(self, obj):
            data = json.dumps(obj).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def log_message(self, *args):
            pass

    with ThreadingHTTPServer(('127.0.0.1', 0), Mirror) as proxy, tempfile.TemporaryDirectory() as tmp:
        threading.Thread(target=proxy.serve_forever, daemon=True).start()
        root = Path(tmp)
        (root / 'lunalauncher.cfg').write_text(
            '[General]\nConfigVersion=1.3\nNetworkRetryLimit=0\nNumberOfConcurrentDownloads=2\n'
            'ProxyType=None\nModrinthMirror=2\nCurseForgeMirror=2\n'
            f'ModrinthMirrorURL=http://127.0.0.1:{proxy.server_port}/modrinth\n'
            f'CurseForgeMirrorURL=http://127.0.0.1:{proxy.server_port}/curseforge\n')
        instance = root / 'instances/categorize'
        mods = instance / 'minecraft/mods'
        mods.mkdir(parents=True)
        (instance / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Categorize\n')
        (instance / 'mmc-pack.json').write_text(json.dumps({'formatVersion': 1, 'components': [
            {'uid': 'net.minecraft', 'version': '1.20.1', 'important': True},
            {'uid': 'net.fabricmc.fabric-loader', 'version': '0.15.11'}]}))
        for i in range(301):
            with zipfile.ZipFile(mods / f'fixture{i}.jar', 'w') as archive:
                archive.writestr('fabric.mod.json', json.dumps({'schemaVersion': 1, 'id': f'fixture{i}', 'version': '1.0'}))
        with patch.dict(os.environ, LUNA_DISABLE_BACKGROUND_DOWNLOADS='1'):
            client = Sidecar(exe, root)
        try:
            client.call('initialize')
            client.ok('resource.list', instance='categorize', kind='mods')
            request = client.start('resource.categories.auto', instance='categorize', kind='mods', locale='en-US')
            assert parallel.wait(7), (peak, client.backlog, list(client.stderr)[-4:])
            start = time.monotonic()
            tasks = client.ok('task.list', runningOnly=True)
            queue = client.ok('aria2.downloads')
            elapsed = time.monotonic() - start
            assert elapsed < 5 and isinstance(queue, list), (elapsed, queue)
            assert any(t['name'] == 'Auto-categorize mods' and t['totalProgress'] == 4 for t in tasks), tasks
            gate.set()
            result = client.response(request, timeout=45)['result']
            assert result['ok'] and result['data']['categorized'] == 301, result
            assert len(fingerprints) == 4, fingerprints
            assert peak == 2, peak
            repeat = client.ok('resource.categories.auto', instance='categorize', kind='mods')
            assert repeat['skippedExisting'] == 301 and repeat['totalConsidered'] == 0, repeat
            print(f'PASS: {peak} concurrent requests, both snapshots in {elapsed:.3f}s, 301 categorized')
        finally:
            gate.set()
            proxy.shutdown()
            client.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    check(parser.parse_args().exe.resolve())
