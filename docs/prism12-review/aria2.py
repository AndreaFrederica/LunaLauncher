"""Windows N01: python -B aria2.py <pinned aria2c.exe> [old|new ...]."""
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
PIN = 'be2099c214f63a3cb4954b09a0becd6e2e34660b886d4c898d260febfe9d70c2'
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
    put(inst/'instance.cfg', b'[General]\nInstanceType=OneSix\nname=N01\nOverrideJavaLocation=true\nJavaArchitecture=64\nJavaRealArchitecture=amd64\n')
    put(inst/'mmc-pack.json', dict(formatVersion=1, components=[dict(uid='net.minecraft', version='1.7.10')]))
    entry = dict(url=origin+urls[0], path=REL, sha1=hashlib.sha1(good).hexdigest(), size=len(good))
    if urls[0]=='/short.jar':
        entry['sha1'] = hashlib.sha1(good[:-32]).hexdigest()  # isolate declared size
    library = dict(name='gtnh.natives:lwjgl3:3.4.3', natives={'windows':'natives-windows'},
                   downloads={'classifiers':{'natives-windows':entry}})
    put(inst/'patches/net.minecraft.json', dict(formatVersion=1, uid='net.minecraft', version='1.7.10',
        mainClass='net.minecraft.client.main.Main', minecraftArguments='--gameDir ${game_directory}', libraries=[library],
        mainJar={'name':'example:client:1', 'MMC-hint':'local', 'MMC-filename':'main.jar'},
        assetIndex=dict(id='fixture', url=origin+'/assets.json', sha1=hashlib.sha1(index).hexdigest(), size=len(index), totalSize=0)))
    put(inst/'libraries/main.jar', good)
    put(root/'assets/indexes/fixture.json', index)
    if len(urls)>1:
        put(root/'library-download-patches.overlay.json5', dict(formatVersion=1, rules=[dict(id='n01',
            match=dict(url=entry['url']), mode='replace', urls=[origin+u for u in urls[1:]])]))


def run(exe, root, case, urls):
    target = root/'libraries'/REL
    hits = []
    seen = set()
    stop = threading.Event()

    def watch():
        while not stop.wait(0.001):
            try:
                if target.exists():
                    seen.add(target.stat().st_size)
            except OSError:
                pass
    started, resume = threading.Event(), threading.Event()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_): pass

        def do_GET(self):
            if self.path != '/assets.json':
                hits.append(dict(path=self.path, marked=self.headers.get('X-N01')=='aria2', targetExists=target.exists()))
            if self.path == '/404.jar':
                self.send_error(404)
                return
            body = {'/assets.json':index, '/bad.jar':bad, '/short.jar':good[:-32]}.get(self.path, good)
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            try:
                if self.path == '/slow.jar':
                    self.wfile.write(body[:4096])
                    started.set()
                    resume.wait(25)
                    body = body[4096:]
                self.wfile.write(body)
            except ConnectionError:
                pass

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        origin = f'http://127.0.0.1:{server.server_port}'
        seed(root, origin, urls)
        threading.Thread(target=server.serve_forever, args=(0.05,), daemon=True).start()
        s = Sidecar(exe, root)
        row = dict(case=case, hits=hits)
        watcher = threading.Thread(target=watch, daemon=True)
        watcher.start()
        try:
            settings = dict(DownloadBackend=1, Aria2Enabled=True, Aria2AutoInstall=False, Aria2FallbackToQt=case=='missingOn',
                Aria2UseLauncherProxy=False, Aria2ExtraArgs='--no-conf=true\n--header=X-N01:aria2\n--max-tries=1',
                NumberOfManualRetries=0, LibraryDownloadPatchesEnabled=len(urls)>1)
            for key,value in settings.items():
                s.ok('settings.set', scope='launcher', key=key, value=value)
                assert s.ok('settings.get', scope='launcher', key=key)['value']==value, key
            s.ok('instance.info', instance='native')
            req = s.start('instance.update', instance='native')
            if case=='cancel':
                row['started'] = started.wait(8)
                if row['started']:
                    resume.wait(0.35)
                row['during'] = [p.suffix for p in target.parent.glob('*')]

                s.send('notifications/cancelled', {'requestId':req}, notification=True)
            try:
                reply = s.response(req, timeout=15 if case=='cancel' else 35)
            except AssertionError as exc:
                if 'timed out' not in str(exc):
                    raise
                row['timeout'] = True
                s.send('notifications/cancelled', {'requestId':req}, notification=True)
                reply = {'error':'timeout'}
            resume.set()
            result = reply.get('result', reply)
            row['ok'] = result.get('ok', False)
            row['error'] = str(result.get('error','')).replace(str(root),'<root>').replace(root.as_posix(),'<root>').replace(origin,'<local>')[:320]
            row['queueAfter'] = [] if row.get('timeout') else [d['status'] for d in s.ok('aria2.downloads') if origin in d['url']]
            if case=='valid' and row['ok']:
                before = len(hits)
                row['cacheOk'] = s.execute('instance.update', instance='native')['ok'] and len(hits)==before
        finally:
            resume.set()
            server.shutdown()
            stop.set()
            watcher.join()
            row['observedSizes'] = sorted(seen)
            s.close()
        row['bytes'] = target.stat().st_size if target.exists() else None
        row['file'] = 'absent' if not target.exists() else ('verified' if target.read_bytes()==good else 'invalid')
        row['leftovers'] = [p.suffix for p in target.parent.glob('*') if p!=target]
        paths = [h['path'] for h in hits]
        success = case in ('valid','httpSwitch','checksumSwitch','missingOn')
        expected = urls[1:] if len(urls)>1 else urls
        if case=='missingOff':
            expected = []
        row['pass'] = (not row.get('timeout') and row['ok']==success and not row['leftovers']
            and row['file']==('verified' if success else 'absent')
            and list(dict.fromkeys(paths))==expected
            and all(h['marked'] != case.startswith('missing') and not h['targetExists'] for h in hits)
            and (case!='valid' or row.get('cacheOk'))
            and (case!='bad' or 'checksum mismatch' in row['error'].lower())
            and (case!='cancel' or (row['started'] and 'removed' in row['queueAfter']))
            and (case!='missingOff' or 'aria2c' in row['error'])
            and (success or not row['observedSizes']))
        return row


def main(tool, versions):
    os.environ['LUNA_DISABLE_BACKGROUND_DOWNLOADS']='1'
    assert sha(tool)==PIN
    failures = []
    for version in versions:
        with tempfile.TemporaryDirectory(prefix='aria2-n01-') as tmp:
            src = INSTALL[version]
            dest = Path(tmp)/'runtime'
            digest = sha(src/CLI)
            idle = check_idle()
            shutil.copytree(src, dest)
            after = check_idle()
            assert digest == sha(dest/CLI) == sha(src/CLI)
            helper = dest/'tools/aria2/aria2c.exe'
            helper.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(tool, helper)
            assert sha(helper)==PIN
            report = dict(cli=digest, aria2=PIN, idleBefore=idle, idleAfter=after, cases=[])
            for case,urls in dict(valid=['/good.jar'], bad=['/bad.jar'], short=['/short.jar'],
                                  checksumSwitch=['/original.jar','/bad.jar','/good.jar'],
                                  httpSwitch=['/original.jar','/404.jar','/good.jar'], cancel=['/slow.jar'],
                                  missingOff=['/good.jar'], missingOn=['/good.jar']).items():
                if case=='missingOff':
                    helper.unlink()  # only the pinned helper in the disposable runtime
                row = run(dest/CLI, Path(tmp)/case, case, urls)
                print(version, case, row['pass'], [h['path'] for h in row['hits']], flush=True)
                if not row['pass']:
                    failures.append((version,case))
                report['cases'].append(row)
                (HERE/f'aria2-{version}.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')

    if failures:
        sys.exit(f'Failed expectations: {failures}')


if __name__=='__main__':
    main(Path(sys.argv[1]), sys.argv[2:] or INSTALL)
