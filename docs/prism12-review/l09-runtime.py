# SPDX-License-Identifier: GPL-3.0-only
"""L09/L10 offline sidecar checks. See l09-runtime.md. Never launch Minecraft."""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import threading
import time
import traceback
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest.mock import patch
from urllib.parse import urlsplit
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / 'tests'))
from api_sidecar_smoke import Sidecar

VERSION = '1.20.1'
SETTING = 'DownloadGameFilesDuringInstanceCreation'
STORE = 'l09-store'
MARK = b'template\x00wins\n'
ASSETS = b'{"objects":{}}'
CASES = ('template', 'off', 'on', 'force-off', 'force-on', 'warning', 'cancel')


def encoded(obj):
    return json.dumps(obj, separators=(',', ':')).encode()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(condition, detail):
    if not condition:
        raise AssertionError(detail)


class Fixture(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, case):
        super().__init__(('127.0.0.1', 0), Handler)
        self.case = case
        self.origin = f'http://127.0.0.1:{self.server_port}'
        self.hits = []
        self.entered = threading.Event()
        self.release = threading.Event()
        jar = io.BytesIO()
        with zipfile.ZipFile(jar, 'w') as archive:
            archive.writestr('fixture.txt', case)
        self.client = jar.getvalue()

        def artifact(path, payload):
            return dict(url=self.origin + path, size=len(payload), sha1=hashlib.sha1(payload).hexdigest())

        package = dict(uid='net.minecraft', name='Minecraft')
        version = dict(version=VERSION, type='release', releaseTime='2023-06-12T00:00:00Z', requires=[])
        libraries = [{'name': 'fixture:l10-missing:1', 'MMC-hint': 'local'}] if case == 'warning' else []
        meta = encoded(dict(formatVersion=1, **package, **version, compatibleJavaMajors=[17],
                            mainClass='net.minecraft.client.main.Main', minecraftArguments='--gameDir ${game_directory}',
                            libraries=libraries, mainJar=dict(name=f'com.mojang:minecraft:{VERSION}:client',
                            downloads=dict(artifact=artifact('/client.jar', self.client))),
                            assetIndex=dict(id='l10-fixture', totalSize=0, **artifact('/assets.json', ASSETS))))
        versions = encoded(dict(formatVersion=1, **package, versions=[dict(**version, recommended=True,
                                sha256=hashlib.sha256(meta).hexdigest())]))
        index = encoded(dict(formatVersion=1, packages=[dict(**package, sha256=hashlib.sha256(versions).hexdigest())]))
        self.routes = {'/index.json': index, '/net.minecraft/index.json': versions,
                       f'/net.minecraft/{VERSION}.json': meta, '/client.jar': self.client, '/assets.json': ASSETS}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_GET(self):
        server = self.server
        path = '/' + urlsplit(self.path).path.lstrip('/')
        server.hits.append(path)
        payload = server.routes.get(path)
        if payload is None:
            self.send_error(404)
            return
        if path == '/client.jar' and server.case == 'cancel':
            server.entered.set()
            if not server.release.wait(60):
                self.send_error(504)
                return
        try:
            self.send_response(200)
            self.send_header('Content-Type', 'application/json' if path.endswith('.json') else 'application/octet-stream')
            self.send_header('Content-Length', str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        except ConnectionError:
            pass  # A cancelled download may already have closed the socket.


def snapshot(root):
    return {p.relative_to(root).as_posix(): digest(p) if p.is_file() else None for p in root.rglob('*')}


def committed(result, store, name):
    dest = store / name
    check(result.get('format') == 'prism' and Path(result['root']).resolve() == dest.resolve(), result)
    check((dest / 'instance.cfg').is_file(), dest)
    pack = json.loads((dest / 'mmc-pack.json').read_text(encoding='utf-8-sig'))
    check(any(c.get('uid') == 'net.minecraft' and c.get('version') == VERSION for c in pack['components']), pack)
    check(not list((store / '.tmp').glob('*')), snapshot(store))
    return dest


def templates(s, root, store):
    for game, suffix in [('minecraft', 'Plain'), ('.minecraft', 'Dot')]:
        source = root / (suffix + '.zip')
        with zipfile.ZipFile(source, 'w') as archive:
            archive.writestr('instance.cfg', '[General]\nInstanceType=OneSix\nname=Fixture\n')
            archive.writestr('mmc-pack.json', encoded(dict(formatVersion=1, components=[
                dict(uid='net.minecraft', version=VERSION, important=True)])))
            archive.writestr(game + '/config/conflict.cfg', b'pack')
            archive.writestr(game + '/keep.txt', b'unchanged')
        original = digest(source)
        for mode in ('Default', 'Off', 'On'):
            name = 'L09' + suffix + mode
            options = {} if mode == 'Default' else {'copyTemplateDir': mode == 'On'}
            result = s.ok('instance.import', source=str(source), targetStoreId=STORE, name=name, **options)
            dest = committed(result, store, name)
            check(result['warnings'] == [], result)
            active = dest / game
            check((active / 'keep.txt').read_bytes() == b'unchanged', dest)
            check((active / 'config/conflict.cfg').read_bytes() == (MARK if mode == 'On' else b'pack'), dest)
            check(not (dest / ('.minecraft' if game == 'minecraft' else 'minecraft')).exists(), dest)
            if mode == 'On':
                check((active / '.l09').read_bytes() == MARK and (active / 'empty').is_dir(), dest)
            else:
                check(not (active / '.l09').exists() and not (active / 'empty').exists(), dest)
        name = 'L09' + suffix + 'Async'
        params = dict(source=str(source), targetStoreId=STORE, name=name, copyTemplateDir=True, downloadGameFiles=False)
        started = s.call('launcher/execute', {'operation': 'neo.task.start', 'parameters': {
            'operation': 'instance.import', 'parameters': params}})
        check(started.get('ok'), started)
        task = started['data']
        deadline = time.monotonic() + 20
        while not task['finished']:
            check(time.monotonic() < deadline, task)
            time.sleep(0.05)
            task = s.ok('neo.task.status', taskId=task['taskId'])
        check(task['state'] == 'succeeded' and task['createdInstanceId'], task)
        check((store / name / game / '.l09').read_bytes() == MARK, task)
        check(digest(source) == original, source)

    # File-vs-directory conflict: partial template, explicit warning, no lost pack data.
    blocked = root / 'blocked.zip'
    with zipfile.ZipFile(source) as original_zip, zipfile.ZipFile(blocked, 'w') as archive:
        for entry in original_zip.namelist():
            archive.writestr(entry, original_zip.read(entry))
        archive.writestr('.minecraft/empty', b'pack-file')
    result = s.ok('instance.import', source=str(blocked), name='L09Blocked', targetStoreId=STORE, copyTemplateDir=True)
    active = committed(result, store, 'L09Blocked') / '.minecraft'
    check(any('template' in w.lower() for w in result['warnings']), result)
    check((active / 'empty').read_bytes() == b'pack-file' and (active / '.l09').read_bytes() == MARK, active)

    # Leave the format/store unspecified so cancellation happens at the first choice.
    before = snapshot(store)
    request = s.start('instance.import', source=str(source), name='L09Cancelled', copyTemplateDir=True)
    event = s.receive(lambda m: m.get('method') == 'launcher/event' and
                      m.get('params', {}).get('kind') == 'input')['params']
    check('vanilla-compatible' in [c.get('id') for c in event['choices']], event)
    s.call('launcher/respond', dict(interactionId=event['interactionId'], value=None, cancel=True))
    check(s.response(request)['result']['ok'] is False, 'cancelled import succeeded')
    check(snapshot(store) == before and not list(root.rglob('L09Cancelled')), 'cancelled import wrote a target')
    check(digest(source) == original, source)


def cancel_download(s, server, params, store):
    sid = s.ok('neo.task.subscribe')['subscriptionId']
    started = s.call('launcher/execute', {'operation': 'neo.task.start', 'parameters': {
        'operation': 'instance.create', 'parameters': params}})
    check(started.get('ok'), started)
    task = started['data']
    task_id = task['taskId']
    deadline = time.monotonic() + 45
    try:
        while not server.entered.wait(0.1):
            task = s.ok('neo.task.status', taskId=task_id)
            check(not task['finished'] and time.monotonic() < deadline, task)
        check(list((store / '.tmp').glob('*/mmc-pack.json')), 'no staged profile during blocked GET')
        check(not list(store.rglob('.l09')), 'template applied before successful creation')
        start = time.monotonic()
        s.ok('neo.task.cancel', taskId=task_id)
        check(time.monotonic() - start < 2, 'cancel did not respond within 2 seconds')
    finally:
        server.release.set()
    # A terminal Neo record alone is insufficient: allow the worker to unwind.
    deadline = time.monotonic() + 15
    while True:
        task = s.ok('neo.task.status', taskId=task_id)
        check(not (store / params['name']).exists(), 'cancelled instance committed')
        if task['finished'] and not list((store / '.tmp').glob('*')):
            break
        check(time.monotonic() < deadline, (task, snapshot(store)))
        time.sleep(0.1)
    check(task['state'] == 'cancelled' and task['cancelRequested'] and not task['createdInstanceId'], task)
    time.sleep(0.3)
    again = s.ok('neo.task.status', taskId=task_id)
    check(again['state'] == 'cancelled' and again['finishedAt'] == task['finishedAt'], again)
    cursor = 0
    snapshots = []
    while True:
        page = s.ok('event.poll', subscriptionId=sid, after=cursor, limit=2)
        check(page['subscriptionId'] == sid and not page['dropped'] and len(page['events']) <= 2, page)
        for event in page['events']:
            cursor += 1
            check(event['sequence'] == cursor and event['kind'] == 'task.snapshot', event)
            if event['task']['taskId'] == task_id:
                snapshots.append(event['task'])
        check(page['nextCursor'] == cursor, page)
        if not page['hasMore']:
            break
        check(page['events'] and time.monotonic() < deadline, page)
    check(s.ok('event.unsubscribe', subscriptionId=sid)['removed'], sid)
    finished = [item for item in snapshots if item['finished']]
    check(len(finished) == 1 and finished[0] == snapshots[-1] and finished[0]['state'] == 'cancelled', snapshots)
    print('cancel events', len(snapshots), 'terminal', len(finished), finished[0]['state'], flush=True)


def downloads(s, server, store, profile):
    case = server.case
    default = case not in ('off', 'force-on')
    check(s.ok('settings.get', scope='launcher', key=SETTING)['value'] is True, 'unexpected default')
    s.ok('settings.set', scope='launcher', key=SETTING, value=default)
    params = dict(name='L10Fixture', version=VERSION, targetStoreId=STORE, copyTemplateDir=True)
    if case.startswith('force-'):
        params['downloadGameFiles'] = not default
    if case == 'cancel':
        cancel_download(s, server, params, store)
        return
    result = s.ok('instance.create', **params)
    dest = committed(result, store, params['name'])
    check((dest / 'minecraft/.l09').read_bytes() == MARK, result)
    check(s.ok('settings.get', scope='launcher', key=SETTING)['value'] is default, 'override changed global setting')
    check(f'/net.minecraft/{VERSION}.json' in server.hits, server.hits)
    client = profile / f'libraries/com/mojang/minecraft/{VERSION}/minecraft-{VERSION}-client.jar'
    assets = profile / 'assets/indexes/l10-fixture.json'
    if case == 'warning':
        check(any('l10-missing' in warning for warning in result['warnings']), result)
    else:
        check(result['warnings'] == [], result)
    if case in ('on', 'force-on'):
        check('/client.jar' in server.hits and '/assets.json' in server.hits, server.hits)
        check(client.read_bytes() == server.client and assets.read_bytes() == ASSETS, (client, assets))
    else:
        check('/client.jar' not in server.hits and '/assets.json' not in server.hits, server.hits)
        check(not client.exists() and not assets.exists(), (client, assets))


def run_case(exe, root, case):
    profile, store, template = root / 'profile', root / 'store', root / 'template'
    for p in (profile, store, template / 'config', template / 'empty'):
        p.mkdir(parents=True)
    (template / 'config/conflict.cfg').write_bytes(MARK)
    (template / '.l09').write_bytes(MARK)
    original = snapshot(template)
    env = {}
    for key in ('TEMP', 'TMP', 'TMPDIR', 'APPDATA', 'LOCALAPPDATA', 'HOME', 'USERPROFILE', 'XDG_CACHE_HOME', 'XDG_CONFIG_HOME', 'XDG_DATA_HOME'):
        path = root / key.lower()
        path.mkdir()
        env[key] = str(path)
    env.update(PATH=str(exe.parent) + os.pathsep + os.environ.get('PATH', ''),
               QT_PLUGIN_PATH=str(exe.parent), QT_QPA_PLATFORM_PLUGIN_PATH=str(exe.parent / 'platforms'),
               NO_PROXY='127.0.0.1,localhost', no_proxy='127.0.0.1,localhost')
    with Fixture(case) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            (profile / 'lunalauncher.cfg').write_text(
                '[General]\nLanguage=en_US\nLocalServiceCache=false\nDownloadBackend=0\nCacheDownloadArtifacts=false\n'
                f'MetaURLOverride={server.origin}/\nResourceURLOverride={server.origin}/\n', encoding='utf-8')
            with patch.dict(os.environ, env):
                s = Sidecar(exe, profile)
            try:
                s.ok('settings.set', scope='launcher', key='MetaURLOverride', value=server.origin + '/')
                s.ok('settings.set', scope='launcher', key='TemplateDir', value=str(template))
                s.ok('instance-store.add', id=STORE, path=str(store), name='L09', format='prism', enabled=True, writable=True)
                if case == 'template':
                    templates(s, root, store)
                else:
                    downloads(s, server, store, profile)
            finally:
                server.release.set()
                s.close()
            check(snapshot(template) == original, 'source template changed')
            check(not list((store / '.tmp').glob('*')), snapshot(store))
            if case == 'cancel':
                check(not list(root.rglob('L10Fixture')) and not list(store.rglob('instance.cfg'))
                      and not list(store.rglob('.l09')), snapshot(store))
        finally:
            server.release.set()
            server.shutdown()
            thread.join()
            print(case, 'HTTP', server.hits, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', type=Path, default=ROOT / 'install-release')
    parser.add_argument('--case', choices=CASES, action='append', help='Repeat to select cases; default: all')
    args = parser.parse_args()
    source = args.install.resolve(strict=True)
    cli = 'lunalauncher-cli.exe'
    expected = digest(source / cli)
    failures = []
    with tempfile.TemporaryDirectory(prefix='l09-') as temp:
        base = Path(temp).resolve()
        check(source not in base.parents and base != source, 'TEMP must be outside the install tree')
        runtime = base / 'runtime'
        shutil.copytree(source, runtime, ignore=shutil.ignore_patterns('*.pdb', 'lunalauncher.cfg', 'accounts.json',
                                                                     'instances', 'vanilla-instances', 'metacache'))
        exe = runtime / cli
        check(digest(exe) == expected, 'CLI changed during copy')
        print('CLI SHA256', expected, flush=True)
        for i, case in enumerate(args.case or CASES):
            try:
                run_case(exe, base / str(i), case)
                print('PASS', case, flush=True)
            except Exception:
                failures.append(case)
                traceback.print_exc()
                print('FAIL', case, flush=True)
        check(digest(exe) == expected, 'runtime CLI changed')
    print('FAILED:', failures, flush=True)
    return int(bool(failures))


if __name__ == '__main__':
    sys.exit(main())
