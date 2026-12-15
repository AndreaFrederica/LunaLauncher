# SPDX-License-Identifier: GPL-3.0-only
"""Verify managed local login, legacy account refresh and reauthentication."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import tempfile
import threading
import time

from api_sidecar_smoke import Sidecar


def verify(executable):
    with tempfile.TemporaryDirectory(prefix='luna-local-auth-') as folder:
        root = Path(folder)
        (root / 'lunalauncher.cfg').write_text('[General]\nLanguage=en_US\nLocalServiceCache=false\n', encoding='utf-8')
        name, password = 'LocalFixture', 'local-fixture-password'
        s = Sidecar(executable, root)
        try:
            login = dict(type='yggdrasil', managedLocal=True, username=name,
                         password=password, sourceName='Local verification fixture')
            first = s.ok('account.login', **login)
            second = s.ok('account.login', **login)
            assert first['internalId'] and first['internalId'] == second['internalId'], 'Re-login changed selection ID'
            assert len(s.ok('account.list')) == 1
            s.ok('account.refresh', account=first['internalId'])
            print('PASS: re-login preserves the selected account ID')
            # This is the same refresh used at the start of instance.launch.
            s.ok('account.refresh', account=name)
            assert s.ok('account.profile', account=name)['name'] == name
            print('PASS: managed local login and immediate token refresh')
        finally:
            s.close()

        accounts_path = root / 'accounts.json'
        saved = json.loads(accounts_path.read_text(encoding='utf-8'))
        config = saved['accounts'][0]['yggdrasilConfig']
        for key in ['authenticateEndpoint', 'refreshEndpoint', 'validateEndpoint', 'profileEndpoint']:
            config.pop(key, None)  # Match accounts created before this fix.
        config['authServerUrl'] = config['sessionServerUrl'] = 'http://127.0.0.1:1'
        accounts_path.write_text(json.dumps(saved), encoding='utf-8')
        s = Sidecar(executable, root)
        try:
            s.ok('account.refresh', account=name)
            started = s.call('launcher/execute', {'operation': 'neo.task.start',
                             'parameters': {'operation': 'account.refresh', 'parameters': {'account': name}}})
            assert started['ok'], started
            task = started['data']
            deadline = time.monotonic() + 20
            while task['state'] not in ['succeeded', 'failed', 'cancelled']:
                assert time.monotonic() < deadline, task
                time.sleep(0.05)
                task = s.ok('neo.task.status', taskId=task['taskId'])
            assert task['state'] == 'succeeded', task
            print('PASS: legacy account repairs missing endpoints/stale service port; async refresh also succeeds')
        finally:
            s.close()
        saved = json.loads(accounts_path.read_text(encoding='utf-8'))
        config = saved['accounts'][0]['yggdrasilConfig']
        assert config['managedLocal'] is True
        assert config['refreshEndpoint'] == '/authserver/refresh', config

        # Force real reauthentication rather than merely checking a copied flag.
        saved['accounts'][0]['ygg']['token'] = 'revoked-synthetic-token'
        accounts_path.write_text(json.dumps(saved), encoding='utf-8')
        instance = root / 'instances' / 'local-auth-fixture'
        instance.mkdir(parents=True)
        (instance / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Local auth fixture\n', encoding='utf-8')
        (instance / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}', encoding='utf-8')
        s = Sidecar(executable, root)
        try:
            developer = s.ok('runtime.info').get('fullDeveloperMode')
            request = s.start('instance.launch', instance='local-auth-fixture', account=name)
            if developer:
                for label, value in [('Username', name), ('Password', password)]:
                    prompt = s.receive(lambda m: m.get('params', {}).get('kind') == 'input', timeout=40)['params']
                    assert label in json.dumps(prompt), prompt
                    s.call('launcher/respond', {'interactionId': prompt['interactionId'], 'value': value})
                # The empty fixture cannot launch a game; authentication must finish
                # and reach the ordinary missing components/agent diagnostic.
                result = s.response(request, timeout=40)['result']
                assert not result['ok'], result
                saved = json.loads(accounts_path.read_text(encoding='utf-8'))
                assert len(saved['accounts']) == 1
                assert saved['accounts'][0]['yggdrasilConfig']['managedLocal'] is True
                s.ok('account.refresh', account=name)
                print('PASS: revoked token reauthenticates and preserves managed service ownership')
            else:
                prompt = s.receive(lambda m: m.get('params', {}).get('kind') in ('input', 'select'), timeout=15)['params']
                assert prompt.get('choices') == ['Cancel', 'Continue'] and 'demo' in json.dumps(prompt).lower(), prompt
                s.call('launcher/respond', {'interactionId': prompt['interactionId'], 'value': 0})
                result = s.response(request, timeout=15)['result']
                assert not result['ok'] and 'Microsoft' in result['error'], result
                print('PASS: local account cannot substitute for Microsoft ownership')
        finally:
            s.close()

        s = Sidecar(executable, root)
        try:
            started = s.call('launcher/execute', {'operation': 'neo.task.start', 'parameters': {
                'operation': 'account.login', 'priority': 'high', 'parameters': {
                'type': 'yggdrasil', 'managedLocal': True, 'username': 'LocalAsync',
                'password': password, 'authUrl': '', 'sessionUrl': '', 'tokenType': 'Standard'}}})
            assert started['ok'], started.get('error')
            task = started['data']
            deadline = time.monotonic() + 20
            while task['state'] not in ['succeeded', 'failed', 'cancelled']:
                assert time.monotonic() < deadline, task['state']
                time.sleep(0.05)
                task = s.ok('neo.task.status', taskId=task['taskId'])
            assert task['state'] == 'succeeded', task.get('error')
            assert s.ok('account.profile', account=task['loginAccountId'])['name'] == 'LocalAsync'
            print('PASS: NeoUI async managed login')
        finally:
            s.close()

        # Two unrelated providers can issue identical profile UUIDs and names.
        # Use synthetic profiles only. Neither provider receives a network request.
        profile = {'id': '0123456789abcdef0123456789abcdef', 'name': 'SameName',
                   'skin': {'id': '', 'url': '', 'variant': ''}, 'capes': []}
        legacy = [{'type': 'Yggdrasil', 'profile': profile, 'active': i == 0,
                   'yggdrasilConfig': {'authServerUrl': f'http://127.0.0.1:{i + 1}/api/yggdrasil'}}
                  for i in range(2)]
        accounts_path.write_text(json.dumps({'formatVersion': 3, 'accounts': legacy}), encoding='utf-8')
        for attempt in range(2):
            s = Sidecar(executable, root)
            try:
                rows = s.ok('account.list')
                ids = [row['internalId'] for row in rows]
                assert len(ids) == len(set(ids)) == 2
                assert all(row['id'] == profile['id'] for row in rows)
                for ambiguous in [profile['id'], profile['name']]:
                    assert not s.execute('account.set-default', account=ambiguous)['ok']
                    assert not s.execute('account.remove', account=ambiguous, confirm=True)['ok']
                if attempt == 0:
                    initial_ids = ids
                    s.ok('account.set-default', account=ids[1])
                else:
                    assert ids == initial_ids
                    assert rows[1]['default'] and not rows[0]['default']
                    s.ok('account.remove', account=ids[0], confirm=True)
                    assert [row['internalId'] for row in s.ok('account.list')] == [ids[1]]
            finally:
                s.close()
        print('PASS: provider collisions, ambiguous references, persistent selection and scoped removal')

        class Provider(BaseHTTPRequestHandler):
            status = 404
            requests = []

            def log_message(self, *_):
                pass

            def do_GET(self):
                # ALI discovery precedes the authentication POST.
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b'{}')

            def do_POST(self):
                payload = json.loads(self.rfile.read(int(self.headers.get('Content-Length', 0))))
                self.requests.append((self.path, self.headers.get_content_type(), self.headers.get('Accept'), payload))
                self.send_response(self.status)
                self.end_headers()
                self.wfile.write(b'{"errorMessage":"Invalid credentials. private-marker"}' if self.status == 403 else b'not JSON')

        server = ThreadingHTTPServer(('127.0.0.1', 0), Provider)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        s = Sidecar(executable, root)
        try:
            url = f'http://127.0.0.1:{server.server_port}'
            password = '  合成+&%/ " \\ ♥  '
            for status in [404, 405, 401, 403, 429]:
                Provider.requests.clear()
                Provider.status = status
                result = s.execute('account.login', type='yggdrasil', username='Synthetic+test@example.invalid', password=password,
                                   authUrl=url, sessionUrl=url)
                assert len(Provider.requests) == 1, 'A rejected login must never be replayed'
                path, content_type, accept, payload = Provider.requests[0]
                assert path == '/authserver/authenticate' and content_type == accept == 'application/json'
                assert payload['username'] == 'Synthetic+test@example.invalid' and payload['password'] == password
                assert payload['agent'] == {'name': 'Minecraft', 'version': 1} and payload['requestUser'] is True
                assert len(payload['clientToken']) == 32
                assert not result['ok'] and f'HTTP {status}' in result['error'], result
                assert 'parse' not in result['error'].lower(), result
                if status == 403:
                    assert 'login credentials' in result['error'] and 'private-marker' not in result['error'], result
            print('PASS: HTTP endpoint and credential errors remain visible after response cleanup')
        finally:
            s.close()
            server.shutdown()
            server.server_close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=Path('install-webui-authfix-release/lunalauncher-cli.exe'))
    verify(parser.parse_args().exe.resolve())
