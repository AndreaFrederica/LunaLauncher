# SPDX-License-Identifier: GPL-3.0-only
"""Offline migration checks: python -B tests/api_migration_smoke.py --exe install-webui-release/lunalauncher-cli.exe"""
import argparse
import gzip
import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import time
import unittest
from unittest.mock import patch
from zipfile import ZipFile

from api_sidecar_smoke import Sidecar


EXE = Path(__file__).resolve().parents[1] / 'install-webui-release/lunalauncher-cli.exe'
INSTANCE = 'migration-client'
ACCOUNT = 'OfflineFixture'
PROFILE_ID = '22345678901234567890123456789012'


class ApiMigrationSmoke(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='luna-api-migration-')
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.client = self.root / 'instances' / INSTANCE
        (self.client / '.minecraft').mkdir(parents=True)
        (self.client / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Migration Fixture\n', encoding='utf-8')
        (self.client / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}', encoding='utf-8')
        for name in ('PrismLauncher', 'PolyMC', 'MultiMC'):
            (self.root / f'{name}_nomigrate.txt').touch()

        # Reserve, but never listen on, a loopback port so incidental proxy requests fail locally.
        guard = socket.socket()
        self.addCleanup(guard.close)
        guard.bind(('127.0.0.1', 0))
        port = guard.getsockname()[1]
        (self.root / 'lunalauncher.cfg').write_text(
            f'[General]\nProxyType=HTTP\nProxyAddr=127.0.0.1\nProxyPort={port}\nCacheDownloadArtifacts=false\n', encoding='utf-8')
        if self._testMethodName == 'test_account':
            account = {'type': 'Offline', 'active': False, 'profile': {
                'id': PROFILE_ID, 'name': ACCOUNT, 'skin': {'id': '', 'url': '', 'variant': ''}, 'capes': []}}
            (self.root / 'accounts.json').write_text(json.dumps({'formatVersion': 3, 'accounts': [account]}), encoding='utf-8')
        env = {key: str(self.root / key) for key in ('HOME', 'USERPROFILE', 'APPDATA', 'LOCALAPPDATA',
                                                       'XDG_CONFIG_HOME', 'XDG_DATA_HOME', 'XDG_CACHE_HOME')}
        for folder in env.values():
            Path(folder).mkdir()
        proxy = f'http://127.0.0.1:{port}'
        env.update({k: proxy for k in ('http_proxy', 'https_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')})
        self.env = env
        self.start_sidecar()

    def start_sidecar(self):
        with patch.dict(os.environ, self.env):
            self.sidecar = Sidecar(EXE, self.root)
        self.addCleanup(self.sidecar.close)
        # Verify isolation before attempting any writes through the API.
        self.assertEqual(Path(self.ok('startup.data-location')['current']).resolve(), self.root)

    def check_result(self, result, operation, success):
        self.assertEqual(result['operation'], operation)
        self.assertIs(result['ok'], success, result.get('error'))
        self.assertEqual(result['exitCode'], 0 if success else 2)
        if not success:
            self.assertTrue(result['error'].strip())

    def ok(self, operation, **params):
        result = self.sidecar.execute(operation, **params)
        self.check_result(result, operation, True)
        return result['data']

    def reject(self, operation, **params):
        self.check_result(self.sidecar.execute(operation, **params), operation, False)

    def test_small_home_skips_index(self):
        self.sidecar.close()
        for i in range(126):
            folder = self.root / 'instances' / f'small-{i:03}'
            folder.mkdir()
            (folder / 'instance.cfg').write_bytes((self.client / 'instance.cfg').read_bytes())
            (folder / 'mmc-pack.json').write_bytes((self.client / 'mmc-pack.json').read_bytes())
        self.start_sidecar()
        self.assertEqual(len(self.ok('instance.list', home=True)), 127)
        self.assertFalse((self.root / 'cache' / 'instance-summaries-v1.json').exists())

    def test_home_summaries(self):
        pack = self.client / 'mmc-pack.json'
        cache = self.root / 'cache' / 'instance-summaries-v1.json'
        self.sidecar.close()
        for i in range(127):
            folder = self.root / 'instances' / f'copy-{i:03}'
            folder.mkdir()
            (folder / 'instance.cfg').write_bytes((self.client / 'instance.cfg').read_bytes())
            (folder / 'mmc-pack.json').write_bytes(pack.read_bytes())
        self.start_sidecar()
        def version():
            row = next(item for item in self.ok('instance.list', home=True) if item['id'] == INSTANCE)
            return row['minecraftVersion'], row['loaderType'], row['loaderVersion']
        pack.write_text(json.dumps({'formatVersion': 1, 'components': [
            {'uid': 'net.minecraft', 'version': '1.20.1'},
            {'uid': 'net.fabricmc.fabric-loader', 'version': '0.16.0'}]}))
        self.assertEqual(version(), ('1.20.1', 'fabric', '0.16.0'))
        stamp = cache.stat().st_mtime_ns
        self.sidecar.close()
        self.start_sidecar()
        self.assertEqual(version(), ('1.20.1', 'fabric', '0.16.0'))
        self.assertEqual(cache.stat().st_mtime_ns, stamp)
        stat = pack.stat()
        pack.write_text(pack.read_text().replace('1.20.1', '1.20.2'))
        os.utime(pack, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        self.assertEqual(version(), ('1.20.2', 'fabric', '0.16.0'))
        pack.write_text('broken')
        self.assertEqual(version()[1], 'unknown')
        self.sidecar.close()
        cache.write_text('broken')
        pack.write_text('{"formatVersion":1,"components":[]}')
        self.start_sidecar()
        self.assertEqual(version(), ('', 'vanilla', ''))
        self.assertTrue(json.loads(cache.read_text()))

    def test_progressive_subscription(self):
        self.sidecar.close()
        for i in range(160):
            folder = self.root / 'instances' / f'watch-{i:03}'
            (folder / '.minecraft' / 'mods').mkdir(parents=True)
            (folder / 'instance.cfg').write_bytes((self.client / 'instance.cfg').read_bytes())
            (folder / 'mmc-pack.json').write_bytes((self.client / 'mmc-pack.json').read_bytes())
        self.start_sidecar()
        rows = self.ok('instance.list', home=True)
        preferred = rows[-1]
        sub = self.ok('instance.changes.subscribe', progressive=True, preferred=preferred['reference'])
        folder = self.root / 'instances' / preferred['id'] / '.minecraft' / 'mods'
        folder.mkdir(exist_ok=True)
        (folder / 'changed.jar').touch()
        deadline = time.monotonic() + 15
        while True:
            events = self.ok('event.poll', subscriptionId=sub['subscriptionId'], after=0)['events']
            if any(e['instance'] == preferred['id'] and 'resources' in e['fields'] for e in events):
                break
            self.assertLess(time.monotonic(), deadline, events)
            time.sleep(.05)
        # A synchronous editor joining mid-registration must have full coverage.
        editor = self.ok('instance.changes.subscribe')
        other = next(row for row in rows if row['id'] != preferred['id'] and row['id'].startswith('watch-'))
        (self.root / 'instances' / other['id'] / '.minecraft' / 'mods' / 'later.jar').touch()
        deadline = time.monotonic() + 10
        while True:
            events = self.ok('event.poll', subscriptionId=editor['subscriptionId'], after=0)['events']
            if any(e['instance'] == other['id'] and 'resources' in e['fields'] for e in events):
                break
            self.assertLess(time.monotonic(), deadline, events)
            time.sleep(.05)

    def test_catalog(self):
        entries = self.sidecar.call('launcher/catalog')['operations']
        schemas = {item['name']: item['inputSchema'] for item in entries if 'inputSchema' in item}
        self.assertIn('uuid:', schemas['instance.rename']['properties']['instance']['description'])
        required = {'list': [], 'get': ['key'], 'set': ['key', 'value'], 'reset': ['key'],
                    'export': [], 'import': ['values']}
        for action, keys in required.items():
            schema = schemas['settings.' + action]
            self.assertEqual(schema['required'], ['scope', *keys])
            self.assertIs(schema['additionalProperties'], False)
            self.assertEqual(schema['properties']['reveal'], {
                'type': 'boolean', 'description': 'Reveal sensitive values.', 'default': False})
        for operation, field in [('instance.copy', 'copyMods'), ('account.login', 'offlineUuidMode'),
                                 ('startup.set-data-location', 'copyData'), ('resource.remove', 'preserveMetadata'),
                                 ('resource.list', 'world'), ('api.batch', 'stopOnError')]:
            self.assertIn(field, schemas[operation]['properties'])
        self.assertIs(schemas['resource.list']['properties']['includeIcons']['default'], True)

    def test_deferred_defaults_and_instance_settings(self):
        # Populate the PATH directory after startup. Only the first request
        # for the default should probe it. No executable is ever launched.
        self.sidecar.close()
        tools = self.root / 'tool fixtures'
        tools.mkdir()
        packs = self.client / '.minecraft' / 'custompacks'
        packs.mkdir()
        with (self.client / 'instance.cfg').open('a', encoding='utf-8') as config:
            config.write('\nGlobalDataPacksPath=custompacks\n')
        self.env['PATH'] = str(tools) + os.pathsep + os.environ.get('PATH', '')
        self.start_sidecar()
        self.ok('instance.list')
        visualvm = tools / ('jvisualvm.exe' if os.name == 'nt' else 'jvisualvm')
        visualvm.touch(mode=0o755)
        key = dict(scope='launcher', key='JVisualVMPath')
        row = self.ok('settings.get', **key)
        self.assertEqual(Path(row['default']), visualvm)
        self.assertEqual(row['default'], row['value'])
        self.ok('settings.set', **key, value='custom-profiler')
        self.assertEqual(self.ok('settings.get', **key)['value'], 'custom-profiler')
        self.assertEqual(Path(self.ok('settings.reset', **key)['value']), visualvm)

        changes = self.ok('instance.changes.subscribe')['subscriptionId']
        (packs / 'pack.zip').touch()
        deadline = time.monotonic() + 5
        while True:
            events = self.ok('event.poll', subscriptionId=changes, after=0)['events']
            if any('resources' in event['fields'] for event in events):
                break
            self.assertLess(time.monotonic(), deadline, events)
            time.sleep(.05)
        instance_key = dict(scope='instance', instance=INSTANCE, key='MinMemAlloc')
        self.ok('settings.set', **instance_key, value=512)
        self.assertEqual(self.ok('settings.get', **instance_key)['value'], 512)
        events = self.ok('event.poll', subscriptionId=changes, after=0)['events']
        self.assertTrue(any('settings' in event['fields'] for event in events), events)

    def test_settings(self):
        toggle = dict(scope='launcher', key='CacheDownloadArtifacts')
        row, = self.ok('settings.list', scope='launcher', filter='cachedownloadartifacts')
        self.assertEqual(row, self.ok('settings.get', **toggle))
        self.assertIs(row['value'], False)
        self.assertEqual((row['type'], row['category'], row['surface']), ('bool', 'downloads', 'shared'))
        self.assertIs(self.ok('settings.set', **toggle, value='yes')['value'], True)
        self.reject('settings.set', **toggle, value='not-a-bool')
        self.assertIs(self.ok('settings.get', **toggle)['value'], True)
        self.assertTrue(self.ok('settings.reset', **toggle)['isDefault'])
        self.reject('settings.get', scope='invalid', key='ProxyPass')
        self.reject('settings.list', scope='instance')
        self.reject('settings.get', scope='launcher', key='UnknownFixtureKey')
        self.reject('settings.set', scope='instance', instance=INSTANCE, key='AssetIntegrityTrusted', value=True)
        ref = self.ok('instance.info', instance=INSTANCE)['reference']
        self.ok('settings.set', scope='instance', instance=ref, key='MinMemAlloc', value=512)
        self.assertIs(self.ok('settings.get', scope='instance', instance=INSTANCE, key='OverrideMemory')['value'], True)

    def test_settings_transfer(self):
        secret = dict(scope='launcher', key='ProxyPass')
        values = {'ProxyPass': 'fixture-only', 'ProxyUser': 'fixture-user', 'UnknownFixtureKey': 17,
                  'CacheDownloadArtifacts': True}
        self.reject('settings.import', scope='launcher', values=values)
        self.assertIs(self.ok('settings.get', scope='launcher', key='CacheDownloadArtifacts')['value'], False)
        self.assertNotEqual(self.ok('settings.get', **secret, reveal=True)['value'], values['ProxyPass'])
        imported = self.ok('settings.import', scope='launcher', values=values, allowSensitive=True)
        self.assertEqual(imported, {'imported': 3, 'skippedUnknown': 1, 'allowSensitive': True})
        masked = self.ok('settings.get', **secret)
        self.assertTrue(masked['sensitive'] and masked['redacted'])
        self.assertEqual((masked['value'], masked['default']), ('***', '***'))
        for reveal in (False, True):
            data = self.ok('settings.export', scope='launcher', reveal=reveal)
            self.assertIs(data['includesSensitive'], reveal)
            self.assertEqual(data['count'], len(data['values']))
            self.assertEqual(data['values']['ProxyUser'], 'fixture-user')
            self.assertEqual(data['values'].get('ProxyPass'), 'fixture-only' if reveal else None)
        self.assertEqual(self.ok('settings.get', **secret, reveal=True)['value'], 'fixture-only')

    def test_selected_mod_checks(self):
        mods = self.client / '.minecraft' / 'mods'
        mods.mkdir(exist_ok=True)
        for name in ('a.jar', 'b.jar.disabled', 'c.jar'):
            (mods / name).touch()
        def skipped(files):
            plan = self.ok('resource.updates.check', instance=INSTANCE, kind='mods',
                           minecraftVersion='1.12.2', loaders=['forge'], files=files)
            self.ok('resource.updates.discard', planId=plan['planId'])
            return {row['fileName'] for row in plan['skipped']}
        self.assertEqual(skipped(['c.jar']), {'c.jar'})
        self.assertEqual(skipped(['a.jar', 'b.jar']), {'a.jar', 'b.jar.disabled'})
        self.assertEqual(skipped([]), set())

    def test_resource_kinds(self):
        game = self.client / '.minecraft'
        def kinds():
            return set(self.ok('instance.info', instance=INSTANCE)['resourceKinds'])
        self.assertFalse(kinds())
        self.assertFalse((game / 'coremods').exists())
        for folder in ('coremods', 'nilmods', 'mods'):
            (game / folder).mkdir(exist_ok=True)
        self.assertEqual(kinds(), {'nilmods'})
        (game / 'coremods' / 'old.jar').touch()
        (game / 'mods' / 'Iris.jar.disabled').touch()
        self.assertEqual(kinds(), {'nilmods', 'coremods', 'mods'})
        (game / 'mods' / 'Angelica-1.0.jar').touch()
        self.assertIn('shaderpacks', kinds())

    def test_instance(self):
        entry, = self.ok('instance.list')
        self.assertEqual(entry['id'], INSTANCE)
        self.assertRegex(entry['reference'], r'^uuid:[a-f0-9]{32}$')
        info = self.ok('instance.info', instance='migration fixture')
        self.assertEqual(Path(info['gameRoot']).resolve(), self.client / '.minecraft')
        self.reject('instance.info', instance='missing')
        self.reject('instance.rename', instance=INSTANCE, name='  ')
        self.assertEqual(self.ok('instance.rename', instance=entry['reference'], name='  New Fixture  '),
                         {'id': INSTANCE, 'name': 'New Fixture', 'uuid': entry['uuid'], 'reference': entry['reference']})
        self.assertEqual(self.ok('instance.group', instance='New Fixture', group='  Group   One ')['group'], 'Group One')
        self.reject('instance.delete', instance=INSTANCE, confirm=False)
        self.assertEqual(self.ok('instance.info', instance=INSTANCE)['group'], 'Group One')
        self.assertEqual(self.ok('instance.group', instance=INSTANCE, group='-')['group'], '')

    def test_delete_with_active_subscriptions(self):
        (self.client / '.minecraft' / 'mods').mkdir()
        self.ok('instance.changes.subscribe')
        self.ok('instance.resources.subscribe', instance=INSTANCE)
        self.ok('instance.delete', instance=INSTANCE, confirm=True, permanent=True)
        self.assertFalse(self.client.exists())

    @unittest.skipUnless(sys.platform == 'win32', 'Windows directory sharing and recycle bin')
    def test_trash_with_active_subscriptions(self):
        mods = self.client / '.minecraft' / 'mods'
        mods.mkdir()
        marker = mods / 'fixture.txt'
        marker.write_text('preserved')
        changes = self.ok('instance.changes.subscribe')['subscriptionId']
        resources = self.ok('instance.resources.subscribe', instance=INSTANCE)['subscriptionId']
        with marker.open('rb'):
            result = self.sidecar.execute('instance.delete', instance=INSTANCE, confirm=True)
            self.assertFalse(result['ok'], result)
            self.assertEqual(result['exitCode'], 1)
        self.assertEqual(marker.read_text(), 'preserved')

        # A failed move must restore both watches without resubscribing.
        (mods / 'after-failure.txt').touch()
        deadline = time.monotonic() + 5
        while True:
            events = self.ok('event.poll', subscriptionId=changes, after=0)['events']
            direct = self.ok('event.poll', subscriptionId=resources, after=0)['events']
            if (any('resources' in event['fields'] for event in events)
                    and any(event['kind'] == 'resource.changed' for event in direct)):
                break
            self.assertLess(time.monotonic(), deadline, (events, direct))
            time.sleep(0.05)

        self.ok('instance.delete', instance=INSTANCE, confirm=True)
        self.assertFalse(self.client.exists())
        self.ok('instance.undo-delete')
        self.assertEqual(marker.read_text(), 'preserved')

    @unittest.skipUnless(sys.platform == 'win32', 'Windows recycle bin')
    def test_other_instance_after_trash(self):
        original = self.ok('instance.info', instance=INSTANCE)['reference']
        other = self.ok('instance.copy', instance=original, name='survivor')['reference']
        self.ok('instance.changes.subscribe')
        self.ok('instance.resources.subscribe', instance=original)
        console = self.ok('instance.console.subscribe', instance=original)
        self.ok('instance.delete', instance=original, confirm=True)
        self.ok('event.unsubscribe', subscriptionId=console['subscriptionId'])
        remaining, = self.ok('instance.list')
        self.assertEqual(remaining['reference'], other)
        self.assertEqual(self.ok('instance.info', instance=other)['name'], 'survivor')
        self.ok('settings.list', scope='instance', instance=other)
        self.ok('instance.console.subscribe', instance=other)
        result = self.sidecar.call('launcher/execute', dict(operation='neo.task.start', parameters=dict(
            operation='instance.launch', priority='high', parameters={'instance': other, 'account': 'missing-fixture'})))
        self.assertTrue(result['ok'], result)
        task = result['data']
        deadline = time.monotonic() + 10
        while not task['finished']:
            self.assertLess(time.monotonic(), deadline, task)
            time.sleep(0.05)
            task = self.sidecar.ok('neo.task.status', taskId=task['taskId'])
        self.assertEqual(task['state'], 'failed', task)
        self.assertIn('account', task['error'].lower(), task)
        self.ok('instance.undo-delete')

    def test_reference_after_restart_and_world_copy(self):
        original = self.ok('instance.info', instance=INSTANCE)['reference']
        self.sidecar.close()
        renamed = self.client.rename(self.client.with_name('renamed-client'))
        self.start_sidecar()
        self.assertEqual(Path(self.ok('instance.info', instance=original)['root']), renamed)
        self.reject('instance.info', instance=INSTANCE)
        target = self.ok('instance.copy', instance=original, name='world-target')
        source = renamed / '.minecraft/saves/Original'
        source.mkdir(parents=True)
        # Minimal compound { Data: { LevelName: "Original" } }.
        (source / 'level.dat').write_bytes(gzip.compress(b'\x0a\0\0\x0a\0\x04Data\x08\0\x09LevelName\0\x08Original\0\0'))
        (source / 'marker').write_bytes(b'world')
        result = self.ok('instance.world.copy-to', sourceInstance=original, targetInstance=target['reference'],
                         world='Original', name='Copied')
        self.assertEqual(result['sourceInstanceReference'], original)
        self.assertEqual(result['targetInstanceReference'], target['reference'])
        self.assertEqual((Path(result['path']) / 'marker').read_bytes(), b'world')

    def test_uuid_survives_directory_reuse(self):
        original = self.ok('instance.info', instance=INSTANCE)['reference']
        def copy():
            return self.ok('instance.copy', instance=original, name='reused-folder')
        first = copy()
        self.assertNotEqual(first['reference'], original)
        self.ok('instance.delete', instance=first['reference'], confirm=True, permanent=True)
        second = copy()
        self.assertEqual(first['id'], second['id'])
        self.assertNotEqual(first['reference'], second['reference'])
        self.reject('instance.rename', instance=first['reference'], name='Wrong instance')
        self.reject('instance.lock.acquire', instance=first['reference'])
        self.assertEqual(self.ok('instance.info', instance=second['id'])['name'], 'reused-folder')
        self.assertEqual(self.ok('instance.info', instance=second['reference'])['id'], first['id'])

    def test_account(self):
        entry, = self.ok('account.list')
        self.assertEqual((entry['id'], entry['type'], entry['profile']['name']), (PROFILE_ID, 'offline', ACCOUNT))
        self.reject('account.set-default', account='missing')
        self.assertEqual(self.ok('account.set-default', account=ACCOUNT)['id'], PROFILE_ID)
        self.reject('account.remove', account=PROFILE_ID, confirm=False)
        self.assertIs(self.ok('account.list')[0]['default'], True)
        self.assertIsNone(self.ok('account.set-default', account='-')['default'])
        self.assertIs(self.ok('account.list')[0]['default'], False)
        self.assertEqual(self.ok('account.remove', account=PROFILE_ID, confirm=True)['removed'], ACCOUNT)
        self.assertEqual(self.ok('account.list'), [])
        self.reject('account.remove', account=PROFILE_ID, confirm=True)

    def test_profile_and_store_adapters(self):
        self.reject('account.profile.check-name', account='missing', name='Fixture')
        self.reject('account.profile.create', account='missing', name='Fixture')
        self.reject('vanilla-instance.provenance', instance=INSTANCE)
        recognizers = self.ok('external-launchers.list-recognizers')['recognizers']
        self.assertTrue(any(item['builtIn'] for item in recognizers))
        self.reject('external-launchers.icon', id='../invalid')
        self.reject('sync.profile.remove', id='../invalid')
        profile = {'id': 'roundtrip', 'name': 'Roundtrip', 'client': {'instanceId': INSTANCE},
                   'server': {'instanceId': 'server'}, 'sync': {'mode': 'bidirectional', 'conflictPolicy': 'ask'}}
        saved = self.ok('sync.profile.save', profile=profile)['profile']
        self.assertEqual(saved['client']['instanceId'], INSTANCE)
        self.assertEqual(saved['client']['instanceReference'], self.ok('instance.info', instance=INSTANCE)['reference'])
        self.assertEqual(self.ok('sync.profile.list')['profiles'], [saved])
        self.assertTrue(self.ok('sync.profile.remove', id='roundtrip')['removed'])
        self.assertEqual(self.ok('sync.profile.list')['profiles'], [])

    def test_startup(self):
        status = self.ok('startup.status')
        self.assertTrue(status['headless'])
        self.assertEqual(Path(status['dataRoot']).resolve(), self.root)
        self.assertEqual(status['migrations'], [])
        self.assertIs(status['setupComplete'], False)
        self.reject('startup.migrate')
        self.reject('startup.migrate', name='fixture', source=str(self.root / 'missing'))
        self.reject('startup.dismiss-migration', name='  ')
        self.reject('startup.dismiss-migration', name=27)
        self.assertEqual(self.ok('startup.status')['dataRoot'], status['dataRoot'])

    def test_resource(self):
        args = dict(instance=self.ok('instance.info', instance=INSTANCE)['reference'], kind='mods')
        source = self.root / 'local-fixture.jar'
        with ZipFile(source, 'w') as jar:
            jar.writestr('fabric.mod.json', json.dumps({'schemaVersion': 1, 'id': 'local_fixture', 'version': '1.0'}))
        self.reject('resource.list', instance=INSTANCE, kind='not-a-kind')
        self.reject('resource.install', **args, source=str(self.root / 'missing.jar'))
        self.assertEqual(self.ok('resource.list', **args), [])
        self.assertEqual(self.ok('resource.install', **args, source=str(source))['fileName'], source.name)
        item, = self.ok('resource.list', **args, includeIcons=False)
        self.assertEqual(item['fileName'], source.name)
        self.assertIs(self.ok('resource.disable', **args, resource=source.name)['enabled'], False)
        disabled = source.name + '.disabled'
        self.assertIs(self.ok('resource.disable', **args, resource=disabled)['changed'], False)
        self.assertIs(self.ok('resource.enable', **args, resource=disabled)['enabled'], True)
        self.reject('resource.remove', **args, resource=source.name, confirm=False)
        self.assertTrue(self.ok('resource.remove', **args, resource=source.name, confirm=True, preserveMetadata=True)['removed'])
        self.assertEqual(self.ok('resource.list', **args), [])
        self.reject('resource.enable', **args, resource=source.name)

    def test_batch(self):
        read = {'operation': 'instance.info', 'parameters': {'instance': INSTANCE}}
        write = {'operation': 'instance.rename', 'parameters': {'instance': INSTANCE, 'name': 'Batch Fixture'}}
        error = {'operation': 'instance.info', 'parameters': {'instance': 'missing'}}
        for invalid in ([], [read] * 101, [write, {'operation': 'api.batch'}], [write, {'operation': 'unknown.fixture'}]):
            self.reject('api.batch', operations=invalid)
        self.assertEqual(self.ok('instance.info', instance=INSTANCE)['name'], 'Migration Fixture')
        for params, count in (({}, 2), ({'stopOnError': False}, 3)):
            steps = [write, error, read]
            batch = self.ok('api.batch', operations=steps, **params)
            self.assertIs(batch['complete'], False)
            self.assertEqual(batch['executed'], count)
            self.assertEqual(len(batch['results']), count)
            for i, result in enumerate(batch['results']):
                self.check_result(result, steps[i]['operation'], i != 1)
            self.assertEqual(self.ok('instance.info', instance=INSTANCE)['name'], 'Batch Fixture')
        batch = self.ok('api.batch', operations=[read, {'operation': 'account.list'}])
        self.assertIs(batch['complete'], True)
        self.assertEqual(batch['results'][0]['data']['name'], 'Batch Fixture')
        self.assertEqual(batch['results'][1]['data'], [])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=EXE)
    args, remaining = parser.parse_known_args()
    EXE = args.exe.resolve(strict=True)
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
