"""P01 supplementary MCP regressions. Python 3.11+: python -B docs/prism12-review/p01-extra.py

cases.csv already cites neo_restricted_downloads_test.py (CF interaction) and
instance_export_smoke.py (archive contents, selection and strict link failures).
Here the launcher imports untouched exports into a fresh profile. MR uses bundled
files: a loopback URL is not an approved Modrinth CDN link. CF also exercises
strict links. No real providers, game launch, GUI or restricted browser flow.
"""
import argparse
import hashlib
import io
import json
import os
import tempfile
import threading
import tomllib
import traceback
import zipfile
from contextlib import closing, contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

from t04 import INSTALLS, Sidecar, launch, stable_copy, status, wait

MC = '1.20.1'
CONFIG = b'p01=true\n'
MR_FILES, MR_PROJECT = '/mr/version_files', '/mr/project/ModP0001'
CF_FILES, CF_PROJECTS = '/cf/mods/files', '/cf/mods'
CF_REF = dict(projectID=100, fileID=200, required=True)
SOURCES = ['/missing.jar', '/corrupt.jar', '/mod.jar']


def archive(entries):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as out:
        for name, value in entries.items():
            out.writestr(zipfile.ZipInfo(name), value if isinstance(value, bytes) else json.dumps(value))
    return buf.getvalue()


def hashes(data):
    return dict(sha1=hashlib.sha1(data).hexdigest(), sha512=hashlib.sha512(data).hexdigest())


JAR = archive({'fabric.mod.json': dict(schemaVersion=1, id='p01_fixture', name='P01', version='1.0')})
HASH = hashes(JAR)


def mr_version(project, version, url, filename, data):
    return dict(project_id=project, id=version, date_published='2026-01-01T00:00:00Z',
                game_versions=[MC], loaders=['fabric'], name='P01', version_number='1.0',
                version_type='release', dependencies=[], files=[dict(primary=True, url=url,
                filename=filename, hashes=hashes(data), size=len(data))])


class Mirror(ThreadingHTTPServer):
    def __init__(self, case, stage, report):
        super().__init__(('127.0.0.1', 0), Handler)
        self.case, self.stage = case, stage
        self.paths = report['requests'] = []
        self.errors = report['mirrorErrors'] = []
        self.entered, self.release, self.replied = (threading.Event() for _ in range(3))
        self.base = base = f'http://127.0.0.1:{self.server_port}'
        sources = SOURCES[:-1] if case == 'exhausted' else SOURCES if case == 'online' else ['/mod.jar']
        self.index = dict(formatVersion=1, game='minecraft', name='P01', versionId='1',
                          dependencies={'minecraft': MC}, files=[dict(path='mods/p01.jar',
                          downloads=[base + path for path in sources], hashes=HASH, fileSize=len(JAR))])
        manifest = dict(manifestType='minecraftModpack', manifestVersion=1, name='P01 CF', version='1',
                        minecraft=dict(version=MC, modLoaders=[]), files=[CF_REF], overrides='overrides')
        self.mr = archive({'modrinth.index.json': self.index, 'overrides/config/p01.txt': CONFIG})
        self.cf = archive({'manifest.json': manifest, 'overrides/config/p01.txt': CONFIG})
        self.file = dict(id=200, modId=100, fileDate='2025-01-01T00:00:00Z', displayName='P01',
                         fileName='p01.jar', downloadUrl=base + '/mod.jar', fileLength=len(JAR),
                         releaseType=1, gameVersions=[MC, 'Fabric'], isAvailable=True,
                         hashes=[dict(algo=1, value=HASH['sha1'])], dependencies=[])
        self.project = dict(id=100, name='P01', slug='p01', classId=6, links=dict(websiteUrl=base + '/p01'))

    def route(self, path, body):
        if path == MR_FILES:
            assert body['algorithm'] == 'sha512' and body['hashes'] == [HASH['sha512']], body
        if path in (CF_FILES, CF_PROJECTS):
            key, expected = ('fileIds', '200') if path == CF_FILES else ('modIds', '100')
            assert list(map(str, body[key])) == [expected], body
        if path == self.stage:
            self.entered.set()
            if self.case == 'cancel':
                assert self.release.wait(40), 'cancel barrier expired'
            elif self.case == 'missing':
                return 200, dict(data=[])
            else:
                # A successful empty MR lookup is a miss, not a transport failure.
                return 404, dict(error='injected metadata failure')
        if path == '/pack.mrpack':
            return 200, self.mr
        if path == '/corrupt.jar':
            return 200, bytes([JAR[0] ^ 1]) + JAR[1:]
        if path == '/mod.jar':
            return 200, JAR
        if path == '/mr/project/PackP001/version':
            return 200, [mr_version('PackP001', 'PackV001', self.base + '/pack.mrpack', 'pack.mrpack', self.mr)]
        if path in ('/mr/project/PackP001', MR_PROJECT):
            kind = 'mod' if path == MR_PROJECT else 'modpack'
            return 200, dict(id=path.split('/')[-1], title='P01', slug='p01-' + kind, project_type=kind,
                             description='P01', body='P01', client_side='required', server_side='optional')
        if path == MR_FILES:
            # The index must retain the installed filename, not the provider's filename.
            return 200, {HASH['sha512']: mr_version('ModP0001', 'ModV0001', self.base + '/mod.jar', 'remote.jar', JAR)}
        if path == CF_FILES:
            return 200, dict(data=[self.file])
        if path == CF_PROJECTS:
            return 200, dict(data=[self.project])
        if path == '/cf/mods/100':
            return 200, dict(data=self.project)
        if path == '/cf/fingerprints':
            matches = [dict(file=dict(self.file, fileFingerprint=int(fp))) for fp in body['fingerprints']]
            return 200, dict(data=dict(exactMatches=matches))
        if path.startswith(('/mr/', '/cf/')):
            self.errors.append('unexpected endpoint: ' + path)
        return 404, {}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        mirror = self.server
        path = urlsplit(self.path).path
        mirror.paths.append(path)
        try:
            raw = self.rfile.read(int(self.headers.get('Content-Length', '0')))
            code, value = mirror.route(path, json.loads(raw) if raw else None)
        except Exception as exc:
            mirror.errors.append(f'{path}: {exc!r}')
            code, value = 500, {}
        binary = isinstance(value, bytes)
        data = value if binary else json.dumps(value).encode()
        try:
            self.send_response(code)
            self.send_header('Content-Type', 'application/octet-stream' if binary else 'application/json')
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        except ConnectionError:
            pass  # cancellation may close the socket before the delayed reply
        finally:
            if path == mirror.stage:
                mirror.replied.set()

    do_POST = do_GET


@contextmanager
def session(exe, profile, mirror):
    store = profile / 'instances'
    store.mkdir(parents=True, exist_ok=True)
    cfg = profile / 'lunalauncher.cfg'
    if not cfg.exists():
        cfg.write_text(f'''[General]
Language=en_US
ModrinthMirror=2
ModrinthMirrorURL={mirror.base}/mr
CurseForgeMirror=2
CurseForgeMirrorURL={mirror.base}/cf
MetaURLOverride={mirror.base}/meta
DownloadBackend=0
NetworkRetryLimit=0
NumberOfManualRetries=0
FallbackMRBlockedMods=false
DownloadsDir={(profile / 'downloads').as_posix()}
ModMetadataDisabled=false
''', encoding='utf-8')
    with closing(Sidecar(exe, profile)) as s:
        stores = s.ok('instance-store.list')['stores']
        target, = [item for item in stores if Path(item['path']).resolve() == store.resolve()]
        yield s, dict(targetStoreId=target['id'], downloadGameFiles=False, copyTemplateDir=False)


def submit(s, options, source):
    return launch(s, 'instance.import', source=str(source), name='P01', targetFormat='prism', **options)


def terminal(s, task, report):
    end = wait(s, task)
    report['tasks'].append({k: end.get(k) for k in ('state', 'createdInstanceId', 'error', 'cancelRequested')})
    return end


def clean(store):
    assert not list((store / '.tmp').glob('*')), 'staging not cleared'
    assert not list(store.glob('*.tmp-*')), 'temporary destination remains'


def installed(store, end, indexed, mr):
    assert end['state'] == 'succeeded' and end.get('createdInstanceId'), end.get('error')
    dest = store / end['createdInstanceId']
    clean(store)
    components = json.loads((dest / 'mmc-pack.json').read_bytes())['components']
    assert any(c['uid'] == 'net.minecraft' and c.get('version') == MC for c in components), components
    game = dest / 'minecraft'
    assert (game / 'config/p01.txt').read_bytes() == CONFIG, 'override mismatch'
    assert (game / 'mods/p01.jar').read_bytes() == JAR, 'installed jar mismatch'
    if indexed:
        index, = (game / 'mods/.index').glob('*.pw.toml')
        data = tomllib.loads(index.read_text(encoding='utf-8'))
        assert data['filename'] == 'p01.jar' and data['x-prismlauncher-lock-update'] is mr, data
        assert data['download']['hash'] == HASH['sha512' if mr else 'sha1'], data
        if mr:
            assert data['update']['modrinth']['mod-id'] == 'ModP0001', data
            assert data['update']['modrinth']['version'] == 'ModV0001', data
        else:
            assert data['update']['curseforge']['project-id'] == 100, data
            assert data['update']['curseforge']['file-id'] == 200, data
    return dest


def cold_read(s, instance, mr):
    rows = s.ok('resource.list', instance=instance, kind='mods', includeIcons=False)
    row, = [item for item in rows if item['id'] == 'p01.jar']
    assert row['status'] == 'installed' and row['lockUpdate'] is mr, row
    meta = row['metadata']
    identity = ('ModP0001', 'ModV0001') if mr else ('100', '200')
    assert (str(meta['projectId']), str(meta['fileId'])) == identity, meta
    assert meta['filename'] == 'p01.jar' and meta['hash'] == HASH['sha512' if mr else 'sha1'], meta


def roundtrip(exe, root, mirror, report, instance, mr, mode):
    fmt = 'modrinth' if mr else 'curseforge'
    output = root / ('export.mrpack' if mr else 'export.zip')
    with session(exe, root / 'source', mirror) as (s, _):
        cold_read(s, instance, mr)
        report['coldRead'] = True
        s.ok('instance.export', instance=instance, output=str(output), format=fmt, name='P01',
             version='1.0', items=['mod', 'gameProfile'], modMode=mode)
    with zipfile.ZipFile(output) as pack:
        assert pack.read('overrides/config/p01.txt') == CONFIG
        assert not any('.index' in Path(n).parts for n in pack.namelist()), 'private index exported'
        files = json.loads(pack.read('modrinth.index.json' if mr else 'manifest.json'))['files']
        if mode == 'links':
            assert files == [CF_REF] and 'overrides/mods/p01.jar' not in pack.namelist(), files
        else:
            assert files == [] and pack.read('overrides/mods/p01.jar') == JAR, files
    report['archiveSha256'] = hashlib.sha256(output.read_bytes()).hexdigest()
    offset = len(mirror.paths)
    profile = root / 'destination'
    with session(exe, profile, mirror) as (s, options):
        end = terminal(s, submit(s, options, output), report)
        installed(profile / 'instances', end, mode == 'links', mr)
        requests = mirror.paths[offset:]
        if mode == 'links':
            assert all(p in requests for p in (CF_FILES, CF_PROJECTS, '/mod.jar')), requests
        else:
            assert not set(SOURCES).intersection(requests), requests
    report['reimported'] = True


def exercise(exe, root, mirror, report, mr, mode):
    profile = root / 'source'
    store = profile / 'instances'
    case = mirror.case
    with session(exe, profile, mirror) as (s, options):
        before = {p.name for p in store.iterdir() if p.is_dir() and p.name != '.tmp'}
        if case == 'online':
            task = launch(s, 'modpack.install', provider='modrinth', projectId='PackP001',
                          versionId='PackV001', name='P01', **options)
        else:
            source = root / ('input.mrpack' if mr else 'input.zip')
            source.write_bytes(mirror.mr if mr else mirror.cf)
            task = submit(s, options, source)
        if case == 'cancel':
            try:
                assert mirror.entered.wait(20), 'did not reach cancellation endpoint'
                assert not status(s, task)['finished'], 'finished before cancellation'
                ack = s.ok('neo.task.cancel', taskId=task['taskId'])
                assert ack['cancelRequested'], ack
            finally:
                mirror.release.set()
            assert mirror.replied.wait(10), 'blocked handler did not return'
        end = terminal(s, task, report)
        paths = mirror.paths
        if case in ('online', 'exhausted'):
            assert [p for p in paths if p in SOURCES] == (SOURCES if case == 'online' else SOURCES[:-1]), paths
        if case == 'online':
            assert all(p in paths for p in ('/mr/project/PackP001/version', '/mr/project/PackP001', '/pack.mrpack')), paths
        if case == 'exhausted':
            assert MR_FILES not in paths, paths
        if mirror.stage:
            assert mirror.entered.is_set(), 'failure occurred before injected stage'
            assert ('/mod.jar' in paths) == mr, paths
            if mirror.stage in (MR_FILES, CF_FILES):
                assert (MR_PROJECT if mr else CF_PROJECTS) not in paths, paths
        if mirror.stage or case == 'exhausted':
            expected = 'cancelled' if case == 'cancel' else 'failed'
            again = status(s, task)
            remaining = {p.name for p in store.iterdir() if p.is_dir() and p.name != '.tmp'} - before
            report['unexpectedDirectories'] = sorted(remaining)
            assert end['state'] == again['state'] == expected and end['finishedAt'] == again['finishedAt'], expected
            assert not end.get('createdInstanceId') and not again.get('createdInstanceId') and not remaining, remaining
            clean(store)
            if expected == 'failed':
                assert end['error'], 'missing failure reason'
            if case == 'missing':
                assert all(text in end['error'] for text in ('projectID=100', 'fileID=200')), end['error']
            return
        dest = installed(store, end, True, mr)
        if mr:
            assert json.loads((dest / 'mrpack/modrinth.index.json').read_bytes()) == mirror.index
        required = ['/mod.jar', MR_FILES, MR_PROJECT] if mr else [CF_FILES, CF_PROJECTS, '/mod.jar']
        assert [paths.index(p) for p in required] == sorted(paths.index(p) for p in required), paths
    roundtrip(exe, root, mirror, report, dest.name, mr, mode)


def cases():
    yield 'mr-online-fallback-bundled', True, 'online', None, 'bundled'
    yield 'mr-all-sources-fail', True, 'exhausted', None, None
    for mode in ('bundled', 'links'):
        yield 'cf-direct-' + mode, False, 'direct', None, mode
    yield 'cf-missing-file', False, 'missing', CF_FILES, None
    for stage in (MR_FILES, MR_PROJECT, CF_FILES, CF_PROJECTS):
        for action in ('fail', 'cancel'):
            yield stage.strip('/').replace('/', '-') + '-' + action, stage.startswith('/mr/'), action, stage, None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', type=Path, default=INSTALLS['review'])
    parser.add_argument('--output', type=Path, help='optional JSON report (default: stdout)')
    args = parser.parse_args()
    if not __debug__:
        parser.error('assertions required; do not use -O')
    os.environ['LUNA_DISABLE_BACKGROUND_DOWNLOADS'] = '1'
    with tempfile.TemporaryDirectory(prefix='p01-') as tmp:
        base = Path(tmp)
        install = base / 'install'
        result = dict(install=stable_copy(args.install.resolve(), install), jarSha512=HASH['sha512'], cases={})
        for name, mr, action, stage, mode in cases():
            report = result['cases'][name] = dict(tasks=[], passed=False)
            with Mirror(action, stage, report) as mirror:
                thread = threading.Thread(target=mirror.serve_forever, daemon=True)
                thread.start()
                try:
                    exercise(install / 'lunalauncher-cli.exe', base / name, mirror, report, mr, mode)
                except Exception as exc:
                    report['failure'] = f'{exc!r} at line {traceback.extract_tb(exc.__traceback__)[-1].lineno}'
                finally:
                    mirror.release.set()
                    mirror.shutdown()
                    thread.join()
                report['passed'] = 'failure' not in report and not mirror.errors
        result['passed'] = all(item['passed'] for item in result['cases'].values())
        text = json.dumps(result, ensure_ascii=False, indent=2)
        for path in (str(base), base.as_posix()):
            text = text.replace(json.dumps(path, ensure_ascii=False)[1:-1], '<temp>')
    if args.output:
        args.output.write_text(text + '\n', encoding='utf-8')
    else:
        print(text)
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
