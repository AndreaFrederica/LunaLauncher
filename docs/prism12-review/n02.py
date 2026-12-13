"""Windows N02: python -B n02.py [old|new ...]."""
from email.utils import formatdate
import time
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile
from datetime import datetime

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT/'tests'))
from api_sidecar_smoke import Sidecar

INSTALL = {'old': ROOT.parents[1]/'luna11-base/PrismLauncher/install-release', 'new': ROOT/'install-release'}
CLI = 'lunalauncher-cli.exe'
REL = 'gtnh/natives/lwjgl3/3.4.3/lwjgl3-3.4.3-natives-windows.jar'
index = b'{"objects":{}}'
buffer = io.BytesIO()
with zipfile.ZipFile(buffer, 'w') as z:
    z.writestr(zipfile.ZipInfo('fixture.dll'), b'not executable! '*8192)
good = buffer.getvalue()
bad = good[:500] + bytes([good[500] ^ 1]) + good[501:]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_idle():
    check = r'''$ErrorActionPreference='Stop'
    $busy = Get-CimInstance Win32_Process | Where-Object {
      ($_.Name -match '^(pixi|pythonw?|meson|ninja|cmd)\.exe$' -and $_.CommandLine -match '(\binstall\s+release\b|meson(\.exe)?"?\s+install\b|ninja.*\sinstall$|pixi_meson.py"?\s+deploy\s+release)') -or
      ($_.Name -match '^(windeployqt.*|robocopy|xcopy)\.exe$' -and $_.CommandLine -match 'install-release')
    }; if ($busy) { $busy | Select-Object Name,ProcessId; exit 1 }'''
    subprocess.run(['powershell.exe', '-NoProfile', '-Command', check], check=True)
    return datetime.now().astimezone().isoformat(timespec='seconds')


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data if isinstance(data, bytes) else json.dumps(data).encode())


def seed(root, origin, urls):
    # Same synthetic OneSix native layout as tests/verify_library_download_patches.py.
    inst = root/'instances/native'
    put(inst/'instance.cfg', b'[General]\nInstanceType=OneSix\nname=N02\nOverrideJavaLocation=true\nJavaArchitecture=64\nJavaRealArchitecture=amd64\n')
    put(inst/'mmc-pack.json', dict(formatVersion=1, components=[dict(uid='net.minecraft', version='1.7.10')]))
    entry = dict(url=origin+urls[0], path=REL, sha1=hashlib.sha1(good).hexdigest(), size=len(good))
    library = dict(name='gtnh.natives:lwjgl3:3.4.3', natives={'windows':'natives-windows'},
                   downloads={'classifiers':{'natives-windows':entry}})
    put(inst/'patches/net.minecraft.json', dict(formatVersion=1, uid='net.minecraft', version='1.7.10',
        mainClass='net.minecraft.client.main.Main', minecraftArguments='--gameDir ${game_directory}', libraries=[library],
        mainJar={'name':'example:client:1', 'MMC-hint':'local', 'MMC-filename':'main.jar'},
        assetIndex=dict(id='fixture', url=origin+'/assets.json', sha1=hashlib.sha1(index).hexdigest(), size=len(index), totalSize=0)))
    put(inst/'libraries/main.jar', good)
    put(root/'assets/indexes/fixture.json', index)
    if len(urls)>1:
        put(root/'library-download-patches.overlay.json5', dict(formatVersion=1, rules=[dict(id='n02',
            match=dict(url=entry['url']), mode='replace', urls=[origin+u for u in urls[1:]])]))


# Exact expected sequence for each independent instance.update.
CASES = {
    'wait429': ['/wait', '/wait'],
    'date429': ['/date','/date'],
    'cancel429': ['/cancel'],
    'exhaust429': ['/busy'] * 3 + ['/backup'],
    'cancelBody': ['/slow'],
    'switch404': ['/missing', '/backup'],
    'switchHash': ['/wrong', '/backup'],
    'relative302': ['/dir/start', '/good'],
    'limit10': [f'/r/{i}' for i in range(10, -1, -1)],
    'limit11': [f'/r/{i}' for i in range(11, 0, -1)] + ['/backup'],
    'created201': ['/created'],
}


def probe(exe, root, case, numeric_zone=False):
    expected = CASES[case]
    cancel = case.startswith('cancel')
    target = root/'libraries'/REL
    hits = []
    ready, release = threading.Event(), threading.Event()
    row = dict(case=case, hits=hits)
    begin = time.monotonic()

    def ms():
        return round((time.monotonic()-begin)*1000)

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            path = self.path
            code, headers, body = 200, {}, good
            if path == '/assets.json':
                body = index
            elif path in ('/cancel','/busy') or (path in ('/wait','/date') and not hits):
                code, body = 429, b'rate limited'
                headers['Retry-After'] = '0' if path == '/busy' else '2'
                if path == '/date':
                    deadline = int(time.time())+3
                    headers['Retry-After'] = formatdate(deadline,usegmt=True)
                    if numeric_zone:
                        headers['Retry-After'] = headers['Retry-After'].replace(' GMT', ' +0000')
                    row['dateDelayMs'] = round((deadline-time.time())*1000)
            elif path == '/missing':
                code, body = 404, b'not found'
            elif path == '/wrong':
                body = bad
            elif path == '/dir/start':
                code, body, headers['Location'] = 302, b'', '../good'
            elif path == '/created':
                code, headers['Location'] = 201, origin+'/unexpected'
            elif path.startswith('/r/') and path != '/r/0':
                code, body = 302, b''
                headers['Location'] = origin+'/r/'+str(int(path[3:])-1)
            elif path not in ('/r/0','/wait','/date','/slow','/backup','/good'):
                code, body = 404, b'unexpected'
            if path != '/assets.json':
                hits.append(dict(path=path, ms=ms(), status=code, targetExists=target.exists(), **headers))
            try:
                self.send_response(code)
                self.send_header('Content-Length',str(len(body)))
                for k,v in headers.items():
                    self.send_header(k,v)
                self.end_headers()
                if path == '/slow':
                    self.wfile.write(body[:4096])
                    ready.set()
                    release.wait(15)
                    body = body[4096:]
                self.wfile.write(body)
                if path == '/cancel':
                    ready.set()
            except ConnectionError:
                pass

    with ThreadingHTTPServer(('127.0.0.1',0), Handler) as server:
        origin = f'http://127.0.0.1:{server.server_port}'
        seed(root, origin, ['/original', expected[0], '/backup'])
        threading.Thread(target=server.serve_forever, args=(0.05,), daemon=True).start()
        client = Sidecar(exe, root)
        try:
            for key,value in dict(DownloadBackend=0, Aria2Enabled=False, Aria2AutoInstall=False,
                                  NumberOfManualRetries=0, LibraryDownloadPatchesEnabled=True).items():
                client.ok('settings.set',scope='launcher',key=key,value=value)
                assert client.ok('settings.get',scope='launcher',key=key)['value']==value, key
            client.ok('instance.info',instance='native')
            begin = time.monotonic()
            req = client.start('instance.update',instance='native')
            if cancel:
                assert ready.wait(8), hits
                time.sleep(0.045 if case=='cancel429' else 0.2)
                row['cancelMs'] = ms()
                client.send('notifications/cancelled', {'requestId':req},notification=True)
            try:
                reply = client.response(req,timeout=6 if cancel else 12)
                row['replyMs'] = ms()
                result = reply.get('result',reply)
                row['ok'] = result.get('ok',False)
                row['error'] = str(result.get('error','')).replace(str(root),'<root>').replace(root.as_posix(),'<root>').replace(origin,'<local>')[:400]
            except AssertionError as exc:
                if 'timed out' not in str(exc):
                    raise
                row.update(timeout=True,ok=False,error='timeout')
                client.send('notifications/cancelled',{'requestId':req},notification=True)
            row['fileAtReply'] = target.exists()
            release.set()
            if cancel:
                time.sleep(max(0, (row['cancelMs']+2350-ms())/1000))
                row['ping'] = client.call('ping') == {}
                row['observedUntilMs'] = ms()
        finally:
            release.set()
            try:
                client.close()
            finally:
                server.shutdown()
    row['file'] = 'absent' if not target.exists() else ('verified' if target.read_bytes()==good else 'invalid')
    row['leftovers'] = [p.suffix for p in target.parent.glob('*') if p!=target]
    paths = [h['path'] for h in hits]
    row['pass'] = (not row.get('timeout') and paths==expected and not row['leftovers']
        and not any(h['targetExists'] for h in hits) and row['ok'] != cancel
        and row['file']==('absent' if cancel else 'verified') and row['fileAtReply'] != cancel
        and (case!='wait429' or 1880 <= hits[1]['ms']-hits[0]['ms'] <= 4000)
        and (case!='date429' or -160 <= hits[1]['ms']-hits[0]['ms']-row['dateDelayMs'] <= 1500)
        and (not cancel or (row['ping'] and row['replyMs']-row['cancelMs']<1000 and 'abort' in row['error'].lower())))
    return row


def main(versions, dates=False):
    os.environ['LUNA_DISABLE_BACKGROUND_DOWNLOADS'] = '1'
    failures = []
    for version in versions:
        with tempfile.TemporaryDirectory(prefix='n02-qt-') as tmp:
            src, dest = INSTALL[version], Path(tmp)/'runtime'
            digest = sha(src/CLI)
            idle = check_idle()
            shutil.copytree(src,dest)
            after = check_idle()
            assert digest==sha(dest/CLI)==sha(src/CLI)
            report = dict(cli=digest, qtNetwork=sha(dest/'Qt6Network.dll'), idleBefore=idle, idleAfter=after, cases=[])
            label = 'n02-dates' if dates else 'n02'
            matrix = [('date429', z) for _ in range(3) for z in (False, True)] if dates else [(c, False) for c in CASES]
            for i, (case, zone) in enumerate(matrix):
                row = probe(dest/CLI, Path(tmp)/str(i), case, zone)
                print(version, case, row['pass'], row['error'][:100], [(h['path'],h['ms']) for h in row['hits']],flush=True)
                if not row['pass']:
                    failures.append((version,case))
                report['cases'].append(row)
                (HERE/f'{label}-{version}.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    if failures:
        sys.exit(f'Failed expectations: {failures}')


if __name__=='__main__':
    dates = sys.argv[1:2] == ['--dates']
    main(sys.argv[2 if dates else 1:] or INSTALL, dates)
