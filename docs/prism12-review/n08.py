"""N08: run from either checkout via python -B; never change either install."""
from hashlib import sha1, sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory
from threading import Thread

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from api_sidecar_smoke import Sidecar

INSTALL = {'new': ROOT / 'install-release', 'old': ROOT.parents[1] / 'luna11-base/PrismLauncher/install-release'}
DLL = 'Luna.Download.dll'
CLI = 'lunalauncher-cli.exe'


def digest(file):
    return sha256(file.read_bytes()).hexdigest()


def probe(exe, profile, fallback, count):
    files = {f'n08-{i}.dat': bytes([65+i])*65536 for i in range(count)}
    hits = []
    ranges = []

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            key = self.path[1:]
            hits.append(key)
            if 'Range' in self.headers:
                ranges.append(self.headers['Range'])
            if key not in payload:
                self.send_error(404)
                return
            data = payload[key]
            self.send_response(200)
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        url = f'http://127.0.0.1:{server.server_port}/'
        manifest = json.dumps({'files': {k: dict(type='file', downloads={'raw': dict(
            url=url+k, size=len(v), sha1=sha1(v).hexdigest())}) for k,v in files.items()}}).encode()
        payload = dict(files, manifest=manifest)
        Thread(target=server.serve_forever, args=(0.05,), daemon=True).start()
        profile.mkdir()
        client = Sidecar(exe, profile)
        try:
            for key, value in [('DownloadBackend', 2), ('LunaDownloadFallbackToQt', fallback)]:
                client.ok('settings.set', scope='launcher', key=key, value=value)
                actual = client.ok('settings.get', scope='launcher', key=key)['value']
                assert actual == value, (key, actual)
            result = client.execute('java.install', name='n08', downloadType='manifest', url=url+'manifest',
                                    checksumType='sha256', checksumHash=sha256(manifest).hexdigest())
        finally:
            server.shutdown()
            client.close()
        logs = ''.join(client.stderr) + ''.join(p.read_text(errors='replace') for p in profile.rglob('*.log'))
        verified = sorted(p.name for p in profile.rglob('n08-*.dat') if p.read_bytes() == files.get(p.name))
        error = '' if result['ok'] else str(result['error']).replace(str(exe.parent), '<runtime>').replace(exe.parent.as_posix(), '<runtime>').replace(url, '<local>/')[:500]
        return dict(fallback=fallback, count=count, ok=result['ok'], gets=sorted(hits), ranges=sorted(ranges), verified=verified,
                    qtWarning=any('Falling back to Qt download' in line and url in line for line in logs.splitlines()), error=error)


def main():
    ready = {k:v for k,v in INSTALL.items() if all((v/f).is_file() for f in (DLL, CLI, 'platforms/qwindows.dll'))}
    report = {'sha256': {k:{f:digest(v/f) for f in (DLL, CLI)} for k,v in ready.items()}, 'cases': []}
    for launcher, source in ready.items():
        with TemporaryDirectory(prefix='n08-') as temp:
            runtime = Path(temp) / 'runtime'
            shutil.copytree(source, runtime)
            assert digest(runtime/CLI) == report['sha256'][launcher][CLI]
            for lib in [launcher, 'missing', *[k for k in ready if k != launcher]]:
                if lib == 'missing':
                    (runtime/DLL).unlink()
                elif lib != launcher:
                    shutil.copyfile(ready[lib]/DLL, runtime/DLL)
                if lib != 'missing':
                    assert digest(runtime/DLL) == report['sha256'][lib][DLL]
                for fallback in ([False] if lib == launcher else [False, True]):
                    for n in [1, 3]:
                        row = probe(runtime/CLI, Path(temp)/f'{lib}-{fallback}-{n}', fallback, n)
                        expected = launcher == 'old' or lib == launcher or fallback
                        warning = launcher == 'new' and fallback
                        reason = 'Cannot load library' if lib == 'missing' else 'luna_download_start_v2'
                        names = [f'n08-{i}.dat' for i in range(n)] if expected else []
                        row.update(cli=launcher, dll=lib, match=(row['ok'] == expected and sorted(set(row['gets'])) == ['manifest', *names]
                                   and row['verified'] == names and row['qtWarning'] == warning
                                   and bool(row['ranges']) == (lib == launcher)
                                   and (expected or reason in row['error'])))
                        row['policyOk'] = row['ok'] == (lib == launcher or fallback)
                        print(row, flush=True)
                        report['cases'].append(row)
    (HERE/'n08-results.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    return 2 if len(ready) < 2 else int(not all(r['match'] for r in report['cases']))


if __name__ == '__main__':
    sys.exit(main())
