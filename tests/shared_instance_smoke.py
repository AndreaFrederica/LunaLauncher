# SPDX-License-Identifier: MPL-2.0
"""Offline shared-host regression. Run with python -B tests/shared_instance_smoke.py -v.

--install points to the complete Windows installation, never to a live data root.
Classic is launched offscreen; this tests activation/attachment, not GUI painting.
"""
import argparse
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
from zipfile import ZipFile

from api_sidecar_smoke import Sidecar


INSTALL = Path(__file__).resolve().parents[1] / 'install-release'
MAIN, OTHER = 'shared-client', 'shared-other'


def until(probe, ready, label, seconds=15):
    deadline = time.monotonic() + seconds
    while True:
        value = probe()
        if ready(value):
            return value
        if time.monotonic() >= deadline:
            raise AssertionError(f'{label}: timed out; last value: {value!r}')
        time.sleep(.05)


@contextmanager
def downloads():
    # Send a partial jar, then hold the response until the test chooses a winner.
    # This avoids a timing race between a fast local download and cancellation.
    buf = io.BytesIO()
    with ZipFile(buf, 'w') as jar:
        jar.writestr('fabric.mod.json', json.dumps(dict(schemaVersion=1, id='shared_fixture', version='1.0')))
    data = buf.getvalue()
    gates = {name: (threading.Event(), threading.Event()) for name in ('cancel.jar', 'disconnect.jar', 'keep.jar')}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            # Qt may route even loopback through the explicitly configured proxy.
            path = self.path.removeprefix(f'http://127.0.0.1:{self.server.server_port}')
            if not path.startswith('/') or path[1:] not in gates:
                self.send_error(404)
                return
            started, release = gates[path[1:]]
            self.send_response(200)
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data[:32])
            started.set()
            if release.wait(60):
                try:
                    self.wfile.write(data[32:])
                except ConnectionError:
                    pass  # Owner aborted the download.

    with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_port, gates, data
        finally:
            for _, release in gates.values():
                release.set()
            server.shutdown()
            thread.join()


def terminate(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=8)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=8)


def drop(client):
    # Unlike Sidecar.close(), do not send stdin EOF before killing the relay.
    process = client.process
    if process.poll() is None:
        process.kill()
    process.wait(timeout=8)
    for stream in (process.stdin, process.stdout, process.stderr):
        try:
            stream.close()
        except BrokenPipeError:
            pass


class SharedInstanceSmoke(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='luna-shared-')
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        self.profile = root / 'data'
        runtime = root / 'runtime'
        for binary in ('lunalauncher.exe', 'lunalauncher-cli.exe'):
            self.assertTrue((INSTALL / binary).is_file(), str(INSTALL / binary))
        shutil.copytree(INSTALL, runtime, ignore=shutil.ignore_patterns('UserData', 'portable.txt'))
        self.exe = runtime / 'lunalauncher-cli.exe'
        for key in (MAIN, OTHER):
            folder = self.profile / 'instances' / key
            (folder / '.minecraft' / 'mods').mkdir(parents=True)
            (folder / 'instance.cfg').write_text(f'[General]\nInstanceType=OneSix\nname={key}\n', encoding='utf-8')
            (folder / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}', encoding='utf-8')
        for name in ('PrismLauncher', 'PolyMC', 'MultiMC'):
            (self.profile / f'{name}_nomigrate.txt').touch()
        fixture = downloads()
        self.port, self.gates, self.jar = fixture.__enter__()
        self.addCleanup(fixture.__exit__, None, None, None)
        # The loopback server rejects proxy requests; only the fixture paths above are served.
        proxy = f'http://127.0.0.1:{self.port}'
        (self.profile / 'lunalauncher.cfg').write_text(
            '[General]\nLanguage=en_US\nShowNewsBar=false\nAutoUpdate=false\nDownloadBackend=0\n'
            f'ProxyType=HTTP\nProxyAddr=127.0.0.1\nProxyPort={self.port}\nNetworkRetryLimit=0\n', encoding='utf-8')
        self.env = dict(QT_QPA_PLATFORM='offscreen', LUNA_DISABLE_BACKGROUND_DOWNLOADS='1',
                        HTTP_PROXY=proxy, HTTPS_PROXY=proxy, ALL_PROXY=proxy, NO_PROXY='127.0.0.1,localhost')
        for key in ('HOME', 'USERPROFILE', 'APPDATA', 'LOCALAPPDATA', 'XDG_CONFIG_HOME', 'XDG_CACHE_HOME', 'XDG_DATA_HOME'):
            (root / key).mkdir()
            self.env[key] = str(root / key)

    def classic(self):
        proc = subprocess.Popen([self.exe.with_name('lunalauncher.exe'), '--dir', self.profile], cwd=self.exe.parent,
                                env={**os.environ, **self.env}, stdin=subprocess.DEVNULL,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(terminate, proc)
        return proc

    def connect(self, starting_host=None, *, primary=False):
        deadline = time.monotonic() + 25
        while True:
            if starting_host is not None:
                self.assertIsNone(starting_host.poll(), 'Classic exited before attachment')
            with patch.dict(os.environ, self.env):
                s = Sidecar(self.exe, self.profile)
            try:
                self.assertEqual(s.response(s.send('ping'), 10).get('result'), {})
            except (AssertionError, BrokenPipeError):
                drop(s)
                # Only the first attach can race Classic's local listener.
                if starting_host is None or time.monotonic() >= deadline:
                    raise
                time.sleep(.15)
                continue
            # The primary stdio process also owns the activated Classic window.
            # EOF closes its session, not that window; reap the host last.
            self.addCleanup(drop if primary else self.close_if_open, s)
            status = s.ok('startup.status')
            self.assertEqual(Path(status['dataRoot']).resolve(), self.profile)
            if starting_host is not None:
                self.assertFalse(status['headless'])
            self.assertEqual(s.ok('event.subscriptions'), [])
            return s

    @staticmethod
    def close_if_open(s):
        if not s.process.stdin.closed:
            s.close()

    def start_classic_host(self):
        host = self.classic()
        def started():
            self.assertIsNone(host.poll())
            return (self.profile / 'logs').is_dir()
        until(started, bool, 'Classic profile initialization', 30)
        return host

    def test_batch_grouping(self):
        host = self.start_classic_host()
        a, b = self.connect(host), self.connect()
        rows = {row['id']: row for row in a.ok('instance.list')}
        refs = [rows[key]['reference'] for key in (MAIN, OTHER)]
        a.ok('instance.group', instance=OTHER, group='Original')
        b.ok('instance.list')
        a.ok('instance.lock.acquire', instance=OTHER)
        denied = b.execute('instance.group-many', instances=refs, group='Blocked')
        self.assertEqual(denied.get('errorCode'), 'instance_locked', denied)
        self.assertEqual(self.info(b, MAIN)['group'], '')
        self.assertEqual(self.info(b, OTHER)['group'], 'Original')
        a.ok('instance.lock.release', instance=OTHER)
        for invalid in ([], [MAIN, 'uuid:deadbeefdead4eefbeefdeadbeefdead']):
            self.assertFalse(b.execute('instance.group-many', instances=invalid, group='Invalid')['ok'])
        self.assertEqual(self.info(b, MAIN)['group'], '')
        result = b.ok('instance.group-many', instances=[*refs, MAIN], group='  Pack   Collection ')
        self.assertEqual(result, {'count': 2, 'group': 'Pack Collection'})
        self.assertEqual([self.info(a, key)['group'] for key in (MAIN, OTHER)], ['Pack Collection'] * 2)
        a.close()
        b.close()
        terminate(host)
        c = self.connect(primary=True)
        self.assertEqual([self.info(c, key)['group'] for key in (MAIN, OTHER)], ['Pack Collection'] * 2)
        c.ok('instance.group-many', instances=refs, group='')
        self.assertEqual([self.info(c, key)['group'] for key in (MAIN, OTHER)], ['', ''])

    def test_instance_references(self):
        # Neither offline copy can safely claim the original UUID. Also give a
        # real instance a missing reference as its display name to catch fallback.
        duplicate = '123456781234423481231234567890ab'
        missing = 'uuid:deadbeefdead4eefbeefdeadbeefdead'
        store = self.profile / 'instances'
        copies = ('offline-a', 'offline-b')
        for key in copies:
            folder = shutil.copytree(store / MAIN, store / key)
            (folder / 'instance.cfg').write_text(
                f'[General]\nInstanceType=OneSix\nname={key}\nuuid={duplicate}\n', encoding='utf-8')
        (store / OTHER / 'instance.cfg').write_text(
            f'[General]\nInstanceType=OneSix\nname={missing}\n', encoding='utf-8')
        a, b = self.connect(primary=True), self.connect()
        listed = {row['id']: row for row in a.ok('instance.list')}
        self.assertEqual(listed[OTHER]['name'], missing)
        for key in (MAIN, OTHER, *copies):
            row = listed[key]
            self.assertIn('uuid', row, f'instance.list missing uuid for {key}')
            self.assertIn('reference', row, f'instance.list missing reference for {key}')
            if key in copies:
                self.assertEqual(row['uuid'], '')
                self.assertEqual(row['reference'], key)
            else:
                self.assertRegex(row['uuid'], r'^[0-9a-f]{32}$')
                self.assertEqual(row['reference'], 'uuid:' + row['uuid'])
            aliases = (key, row['reference'], row['uuid']) if row['uuid'] else (key,)
            for alias in aliases:
                for op in ('instance.info', 'instance.get'):
                    with self.subTest(op=op, alias=alias):
                        obj = b.ok(op, instance=alias)
                        for field in ('id', 'uuid', 'reference'):
                            self.assertEqual(obj[field], row[field])
                        root = obj['paths']['root'] if op == 'instance.get' else obj['root']
                        self.assertEqual(Path(root).resolve(), store / key)

        ref = listed[MAIN]['reference']
        for invalid in (missing, 'uuid:' + duplicate, 'uuid:' + MAIN, 'uuid:' + '0' * 32, ref + 'junk'):
            for op in ('instance.info', 'instance.get', 'instance.lock.acquire', 'instance.rename'):
                with self.subTest(op=op, invalid=invalid):
                    params = {'name': 'Wrong target'} if op == 'instance.rename' else {}
                    result = a.execute(op, instance=invalid, **params)
                    self.assertIs(result['ok'], False, result)
        for key in (MAIN, OTHER, *copies):
            self.assertEqual(self.info(b, key)['name'], listed[key]['name'])
            self.lock(b, 'status', None, False, key)

        sb = self.subscribe(b)
        b.ok('instance.info', instance=ref)
        a.ok('instance.rename', instance=MAIN, name='Legacy edit')
        self.assertEqual(self.changed(b, sb, 'name')['instanceReference'], ref)
        self.denied(b, 'instance.rename', 'stale_write', key=ref, name='Stale edit')
        self.assertEqual(self.info(b)['name'], 'Legacy edit')
        sa = self.subscribe(a)
        b.ok('instance.rename', instance=ref, name='UUID edit')
        self.assertEqual(self.changed(a, sa, 'name')['instanceReference'], ref)
        self.assertEqual(self.info(a)['name'], 'UUID edit')
        self.assertEqual(self.info(a)['reference'], ref)

        cursor = 0
        for owner_key, peer_key in ((ref, MAIN), (MAIN, ref)):
            self.lock(a, 'acquire', sa['sessionId'], True, owner_key, expected=MAIN)
            self.lock(b, 'status', sa['sessionId'], False, peer_key, expected=MAIN)
            event = self.changed(b, sb, 'lock', cursor)
            self.assertEqual(event['instanceReference'], ref)
            for op in ('instance.lock.acquire', 'instance.lock.release', 'instance.set-notes'):
                params = {'notes': 'Blocked'} if op == 'instance.set-notes' else {}
                self.denied(b, op, 'instance_locked', key=peer_key, **params)
            self.lock(a, 'release', None, False, peer_key, expected=MAIN)
            unlocked = self.changed(b, sb, 'lock', event['sequence'])
            self.assertEqual(unlocked['instanceReference'], ref)
            cursor = unlocked['sequence']
            self.lock(b, 'status', None, False, owner_key, expected=MAIN)

    def test_classic_first(self):
        host = self.start_classic_host()
        a = self.connect(host)
        b = self.connect()
        self.assertFalse(b.ok('startup.status')['headless'])
        self.exercise(a, b)
        self.assertIsNone(host.poll())

    def test_sidecar_first(self):
        a = self.connect(primary=True)
        self.assertTrue(a.ok('startup.status')['headless'])
        b = self.connect()  # Must already accept clients before Classic starts.
        self.assertTrue(b.ok('startup.status')['headless'])
        before = self.subscribe(a)
        a.ok('instance.rename', instance=MAIN, name='Before activation')
        self.assertEqual(self.info(b)['name'], 'Before activation')
        # LocalPeer redirects activation to the first host, not a second writer.
        self.assertEqual(self.classic().wait(timeout=25), 0)
        until(lambda: a.ok('startup.status'), lambda x: x['headless'] is False, 'Classic activation')
        self.assertFalse(b.ok('startup.status')['headless'])
        self.assertEqual(a.call('ping'), {})
        self.assertEqual(self.info(b)['name'], 'Before activation')
        self.assertEqual(self.subscribe(a)['sessionId'], before['sessionId'])
        self.assertIn(before['subscriptionId'], [e['subscriptionId'] for e in a.ok('event.subscriptions')])
        for entry in a.ok('event.subscriptions'):
            self.assertTrue(a.ok('event.unsubscribe', subscriptionId=entry['subscriptionId'])['removed'])
        remaining = self.exercise(a, b)
        self.lock(a, 'acquire', before['sessionId'], True)
        a.process.stdin.close()
        self.released(remaining)
        self.assertIsNone(a.process.poll(), 'Classic host exited with its first stdin session')
        self.assertFalse(remaining.ok('startup.status')['headless'])
        self.assertEqual(self.info(self.connect())['name'], 'During keep.jar')

    def info(self, s, key=MAIN):
        result = s.ok('instance.info', instance=key)
        self.assertEqual(result['id'], key)
        self.assertEqual(Path(result['root']).resolve(), self.profile / 'instances' / key)
        return result

    def subscribe(self, s):
        sub = s.ok('instance.changes.subscribe')
        for key in ('sessionId', 'subscriptionId'):
            self.assertIsInstance(sub[key], str)
            self.assertTrue(sub[key])
        self.assertIs(type(sub['revision']), int)
        self.assertGreaterEqual(sub['revision'], 0)
        return sub

    def changed(self, s, sub, field, after=0):
        sid = sub['subscriptionId']
        def poll():
            page = s.ok('event.poll', subscriptionId=sid, after=after)
            self.assertEqual(page['subscriptionId'], sid)
            self.assertEqual(page['dropped'], 0)
            for event in page['events']:
                self.assertEqual(event['kind'], 'instance.changed')
                self.assertEqual(event['subscriptionId'], sid)
                self.assertIsInstance(event['instance'], str)
                self.assertIsInstance(event['fields'], list)
                self.assertTrue(all(isinstance(f, str) for f in event['fields']))
                self.assertIs(type(event['revision']), int)
                if event['instance'] == MAIN and field in event['fields']:
                    self.assertGreater(event['revision'], sub['revision'])
                    return event
        event = until(poll, bool, f'{field} notification')
        self.assertGreater(event['sequence'], after)
        self.assertEqual(poll(), event, 'poll must not consume history')
        push = s.receive(lambda msg: msg.get('method') == 'launcher/stream' and
                         msg['params']['subscriptionId'] == sid and event in msg['params']['events'], 8)
        self.assertEqual(push['params']['dropped'], 0)
        return event

    def denied(self, s, op, code, *, key=MAIN, **params):
        result = s.execute(op, instance=key, **params)
        self.assertIs(result['ok'], False, result)
        self.assertEqual(result.get('errorCode'), code, result)

    def edits(self, a, b, sa, sb):
        self.assertEqual(self.info(a)['name'], self.info(b)['name'])
        a.ok('instance.rename', instance=MAIN, name='First writer')
        first = self.changed(b, sb, 'name')
        # Poll/push must not silently advance the revision last read via info.
        self.denied(b, 'instance.rename', 'stale_write', name='Stale writer')
        self.assertEqual(self.info(a)['name'], 'First writer')
        # B's stale name must not block a different field or overwrite A's name.
        b.ok('instance.set-notes', instance=MAIN, notes='独立 notes')
        note = self.changed(a, sa, 'notes')
        self.assertGreater(note['revision'], first['revision'])
        fresh = self.info(b)
        self.assertEqual((fresh['name'], fresh['notes']), ('First writer', '独立 notes'))
        b.ok('instance.rename', instance=MAIN, name='Refreshed writer')
        retry = self.changed(a, sa, 'name', note['sequence'])
        self.assertGreater(retry['revision'], note['revision'])
        self.assertEqual(self.info(a)['name'], 'Refreshed writer')
        self.assertEqual(self.info(a)['notes'], '独立 notes')
        # Independent of the rejected-write path: start at a common snapshot,
        # then change two different fields without an intervening read.
        self.info(b)
        b.ok('instance.set-notes', instance=MAIN, notes='new notes')
        a.ok('instance.rename', instance=MAIN, name='Merged name')
        merged = self.info(b)
        self.assertEqual((merged['name'], merged['notes']), ('Merged name', 'new notes'))
        self.info(a)
        b.ok('instance.set-notes', instance=MAIN, notes='Latest notes')
        self.denied(a, 'instance.set-notes', 'stale_write', notes='stale notes')
        self.assertEqual(self.info(a)['notes'], 'Latest notes')

    def lock(self, s, action, owner, mine, key=MAIN, *, expected=None):
        result = s.ok('instance.lock.' + action, instance=key)
        self.assertEqual(result['instance'], expected or key)
        self.assertIs(result['locked'], bool(owner), result)
        self.assertIs(result['mine'], mine, result)
        self.assertIn('owner', result)
        if owner:
            self.assertEqual(result['owner'], owner)
        else:
            self.assertFalse(result['owner'])

    def exercise(self, a, b):
        sa, sb = self.subscribe(a), self.subscribe(b)
        self.assertNotEqual(sa['sessionId'], sb['sessionId'])
        self.assertNotEqual(sa['subscriptionId'], sb['subscriptionId'])
        self.assertFalse(b.execute('event.poll', subscriptionId=sa['subscriptionId'])['ok'])
        self.assertFalse(b.ok('event.unsubscribe', subscriptionId=sa['subscriptionId'])['removed'])
        self.lock(a, 'status', None, False)
        self.edits(a, b, sa, sb)
        key = dict(scope='instance', instance=MAIN, key='MinMemAlloc')
        b.ok('settings.get', **key)
        a.ok('settings.set', **key, value=640)
        self.changed(b, sb, 'setting:MinMemAlloc')
        self.assertEqual(b.execute('settings.set', **key, value=768).get('errorCode'), 'stale_write')
        self.assertEqual(b.ok('settings.get', **key)['value'], 640)
        b.ok('settings.set', **key, value=768)
        self.assertEqual(a.ok('settings.get', **key)['value'], 768)
        # Simulate Classic's atomic profile saves without using the API writer.
        root = self.profile / 'instances' / MAIN
        cursor = 0
        for padding in (1, 2):
            staged = root / 'pack.tmp'
            staged.write_text('{"formatVersion":1,"components":[]}' + ' ' * padding, encoding='utf-8')
            # Windows can briefly deny delete-sharing while Classic reads the profile.
            deadline = time.monotonic() + 3
            while True:
                try:
                    staged.replace(root / 'mmc-pack.json')
                    break
                except PermissionError:
                    if os.name != 'nt' or time.monotonic() >= deadline:
                        raise
                    time.sleep(.05)
            cursor = self.changed(b, sb, 'components', cursor)['sequence']
        self.lock(a, 'acquire', sa['sessionId'], True)
        self.lock(b, 'status', sa['sessionId'], False)
        self.denied(b, 'instance.lock.acquire', 'instance_locked')
        self.denied(b, 'instance.lock.release', 'instance_locked')
        self.assertEqual(self.info(b)['notes'], 'Latest notes')
        self.denied(b, 'instance.rename', 'instance_locked', name='Forbidden')
        self.info(b, OTHER)
        b.ok('instance.rename', instance=OTHER, name='Other instance')
        self.assertEqual(self.info(a, OTHER)['name'], 'Other instance')
        self.assertEqual(self.info(a)['name'], 'Merged name')
        a.ok('instance.rename', instance=MAIN, name='Owner allowed')
        self.lock(a, 'release', None, False)
        self.lock(b, 'status', None, False)
        self.lock(b, 'acquire', sb['sessionId'], True)
        b.close()
        self.released(a)
        c = self.connect()
        sc = self.subscribe(c)
        self.assertNotIn(sc['sessionId'], (sa['sessionId'], sb['sessionId']))
        self.assertFalse(c.execute('event.poll', subscriptionId=sb['subscriptionId'])['ok'])
        self.assertGreater(sc['revision'], sb['revision'])
        self.assertEqual(self.info(c)['name'], 'Owner allowed')
        self.lock(c, 'acquire', sc['sessionId'], True)
        self.changed(c, sc, 'lock')
        self.lock(a, 'acquire', sa['sessionId'], True, OTHER)
        drop(c)
        self.released(a)
        self.lock(a, 'status', sa['sessionId'], True, OTHER)
        self.lock(a, 'release', None, False, OTHER)
        peer, agent = self.connect(), self.connect()
        self.assertEqual(self.info(peer)['name'], 'Owner allowed')
        self.assertEqual(self.info(agent)['notes'], 'Latest notes')
        # Fresh relays have identical JSON-RPC counters. Send both requests
        # before collecting either response; IDs are scoped to the connection.
        left = peer.start('instance.info', instance=MAIN)
        right = agent.start('instance.info', instance=OTHER)
        self.assertEqual(left, right)
        self.assertEqual(agent.response(right)['result']['data']['id'], OTHER)
        self.assertEqual(peer.response(left)['result']['data']['id'], MAIN)
        self.tasks(a, peer, agent)
        return agent

    def released(self, s):
        until(lambda: s.ok('instance.lock.status', instance=MAIN), lambda x: not x['locked'], 'disconnect unlock')
        self.lock(s, 'status', None, False)

    def public_task(self, snapshot, tid):
        self.assertEqual(snapshot['taskId'], tid)
        for key in ('state', 'progress', 'total', 'finished'):
            self.assertIn(key, snapshot)
        private = {'status', 'error', 'name', 'details', 'interaction', 'children', 'steps', 'summary', 'conflictKey',
                   'reads', 'writes', 'deviceCode', 'deviceUrl', 'deviceExpiresIn', 'idempotencyKey'}
        self.assertFalse(private.intersection(snapshot), private.intersection(snapshot))

    def tasks(self, a, peer, agent):
        target = Path(self.info(a)['modsRoot'])
        self.assertTrue(target.resolve().is_relative_to(self.profile))
        seen = set()
        transient = self.connect()
        for name, owner, observer, final in [('cancel.jar', peer, a, 'cancelled'),
                                             ('disconnect.jar', transient, peer, 'cancelled'),
                                             ('keep.jar', a, peer, 'succeeded')]:
            started, release = self.gates[name]
            request = {'operation': 'neo.task.start', 'parameters': {
                'operation': 'resource.install', 'idempotencyKey': 'shared-retry-key',
                'parameters': {'instance': MAIN, 'kind': 'mods', 'source': f'http://127.0.0.1:{self.port}/{name}'}}}
            result = owner.call('launcher/execute', request)
            self.assertTrue(result['ok'], result)
            tid = result['data']['taskId']
            self.assertTrue(tid)
            self.assertNotIn(tid, seen, 'retry key must not cross sessions')
            seen.add(tid)
            try:
                if not started.wait(12):
                    self.fail(f"fixture not reached: {owner.ok('neo.task.status', taskId=tid)}")
                retry = owner.call('launcher/execute', request)
                self.assertTrue(retry['ok'], retry)
                self.assertEqual(retry['data']['taskId'], tid)
                sid = agent.ok('neo.task.subscribe', taskId=tid)['subscriptionId']
                for reader in (owner, observer, agent):
                    state = reader.ok('neo.task.status', taskId=tid)
                    self.assertEqual(state['state'], 'running', state)
                    listed, = [t for t in reader.ok('neo.task.list')['tasks'] if t['taskId'] == tid]
                    for snapshot in (state, listed):
                        if reader is owner:
                            self.assertEqual(snapshot['idempotencyKey'], 'shared-retry-key')
                        else:
                            self.public_task(snapshot, tid)
                if final == 'succeeded':
                    # Same destination and same retry key, but a different owner.
                    # It must queue independently, not attach to or cancel A's write.
                    queued = agent.call('launcher/execute', request)
                    self.assertTrue(queued['ok'], queued)
                    other = queued['data']['taskId']
                    self.assertNotIn(other, seen)
                    self.assertEqual(agent.ok('neo.task.status', taskId=other)['state'], 'queued')
                    agent.ok('neo.task.cancel', taskId=other)
                    self.assertEqual(agent.ok('neo.task.status', taskId=other)['state'], 'cancelled')
                    self.assertEqual(owner.ok('neo.task.status', taskId=tid)['state'], 'running')
                self.assertFalse((target / name).exists())
                denied = observer.execute('neo.task.cancel', taskId=tid)
                self.assertIs(denied['ok'], False, denied)
                self.assertEqual(agent.ok('neo.task.status', taskId=tid)['state'], 'running')
                self.info(observer)
                observer.ok('instance.rename', instance=MAIN, name='During ' + name)
                self.assertEqual(self.info(agent)['name'], 'During ' + name)
                if owner is transient:
                    drop(owner)
                    until(lambda: agent.ok('neo.task.status', taskId=tid), lambda x: x['finished'], 'owner disconnected')
                elif final == 'cancelled':
                    owner.ok('neo.task.cancel', taskId=tid)
            finally:
                release.set()
            state = until(lambda: agent.ok('neo.task.status', taskId=tid), lambda x: x['finished'], name)
            self.assertEqual(state['state'], final, state)
            events = until(lambda: agent.ok('event.poll', subscriptionId=sid)['events'],
                           lambda es: es and es[-1]['task']['finished'], 'terminal task snapshot')
            self.public_task(state, tid)
            for event in events:
                self.assertEqual(event['kind'], 'task.snapshot')
                self.public_task(event['task'], tid)
            terminal = agent.receive(lambda m: m.get('method') == 'launcher/stream' and
                                     m['params']['subscriptionId'] == sid and
                                     any(e['task']['finished'] for e in m['params']['events']), 8)
            for event in terminal['params']['events']:
                self.public_task(event['task'], tid)
            self.assertEqual(events[-1]['task']['state'], final)
            self.assertTrue(agent.ok('event.unsubscribe', subscriptionId=sid)['removed'])
            self.assertFalse(agent.execute('event.poll', subscriptionId=sid)['ok'])
            if final == 'succeeded':
                self.assertEqual((target / name).read_bytes(), self.jar)
            self.assertFalse((target / 'cancel.jar').exists())
            self.assertFalse((target / 'disconnect.jar').exists())
            self.assertEqual(self.info(a)['name'], 'During ' + name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--install', type=Path, default=INSTALL)
    args, rest = parser.parse_known_args()
    INSTALL = args.install.resolve()
    unittest.main(argv=[sys.argv[0], *rest])
