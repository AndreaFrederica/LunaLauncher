# SPDX-License-Identifier: GPL-3.0-only
"""Verify native startup resolution and repeated launches in real Tauri windows.

pixi run python tests/neo_ui_startup_smoke.py --exe install-neo-ui-api/luna-neo-ui.exe
Uses only disposable data directories and closes only processes started here.
"""
import argparse
from contextlib import ExitStack
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import threading

from webui_smoke import temporary_profile, wait_until


PROBE = r"""
const config = __CONFIG__;
const report = value => fetch(config.url, {method: 'POST', body: JSON.stringify({tag: config.tag, ...value})});
const ok = async (operation, parameters = {}) => {
  const reply = await window.__TAURI__.core.invoke('launcher_request', {
    method: 'launcher/execute', parameters: {operation, parameters}
  });
  if (!reply.ok) throw new Error(JSON.stringify(reply));
  return reply.data;
};
async function run() {
  const info = await ok('runtime.info');
  if (info.dataRoot.replaceAll('\\', '/').toLowerCase() !== config.profile.toLowerCase()) throw new Error('Wrong profile');
  const subscription = await ok('instance.console.subscribe', {instance:'fixture'});
  await window.__TAURI__.event.listen('neo-ui-activated', async () => {
    try {
      // A replacement backend would reject this subscription.
      await ok('event.poll', {subscriptionId: subscription.subscriptionId, after:0});
      await report({stage:'activated'});
    } catch (error) { await report({stage:'error', error:String(error)}); }
  });
  await window.__TAURI__.window.getCurrentWindow().minimize();
  await report({stage:'ready'});
  const timer = setInterval(async () => {
    const action = await (await fetch(config.url + config.tag)).text();
    if (action === 'close') {
      clearInterval(timer);
      await window.__TAURI__.window.getCurrentWindow().close();
    }
  }, 150);
}
run().catch(error => report({stage:'error', error:String(error)}));
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', required=True, type=Path)
    parser.add_argument('--cli', type=Path)
    args = parser.parse_args()
    executable = args.exe.resolve(strict=True)
    cli = (args.cli or executable.with_name('lunalauncher-cli.exe' if os.name == 'nt' else 'lunalauncher')).resolve(strict=True)
    events, commands = queue.Queue(), {}
    env = dict(os.environ, LUNA_LAUNCHER_CLI=str(cli))
    for variable in ('LUNA_LAUNCHER_DATA', 'LUNALAUNCHER_DATA_DIR', 'LUNA_WEB_UI'):
        env.pop(variable, None)

    class Receiver(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def reply(self, body):
            self.send_response(200)
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self):
            events.put(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
            self.reply(b'OK')

        def do_GET(self):
            self.reply(commands.pop(self.path.lstrip('/'), '').encode())

    server = ThreadingHTTPServer(('127.0.0.1', 0), Receiver)
    thread = threading.Thread(target=server.serve_forever)
    thread.start()
    try:
        with temporary_profile() as temporary, ExitStack() as cleanup:
            root = Path(temporary)

            def context(directory=None, environment=env, binary=cli):
                command = [str(binary), '--cli', '--print-startup-context']
                if directory is not None:
                    command.extend(['--dir', str(directory)])
                result = subprocess.run(command, env=environment, capture_output=True, check=True, timeout=15)
                return json.loads(result.stdout)

            # The pending CLI must not acquire the profile or open logs before
            # single-instance arbitration. EOF cancels it without starting MCP.
            pending = root / 'pending'
            pending.mkdir()
            handshake = [str(cli), '--dir', str(pending), '--mcp', '--print-startup-context']
            expected = context(pending)
            cancelled = subprocess.run(handshake, input=b'', env=env, capture_output=True, check=True, timeout=15)
            assert json.loads(cancelled.stdout) == expected and not (pending / 'logs').exists()
            # Coalesce the resume byte and first request in one pipe write.
            request = {'id': 1, 'jsonrpc': '2.0', 'method': 'launcher/execute',
                       'params': {'operation': 'runtime.info', 'parameters': {}}}
            with subprocess.Popen(handshake, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL) as child:
                timeout = threading.Timer(20, child.kill)
                timeout.start()
                try:
                    assert json.loads(child.stdout.readline()) == expected
                    child.stdin.write(b'+' + json.dumps(request).encode() + b'\n')
                    child.stdin.flush()
                    response = next(msg for msg in map(json.loads, child.stdout) if msg.get('id') == 1)
                    assert Path(response['result']['data']['dataRoot']) == pending
                    child.stdin.close()
                    assert child.wait(timeout=15) == 0
                finally:
                    timeout.cancel()
                    if child.poll() is None:
                        child.kill()
            print('PASS: startup cancellation and first MCP request on the same pipe', flush=True)

            profiles = {tag: root / tag for tag in ('first', 'other')}
            for tag, profile in profiles.items():
                client = profile / 'instances/fixture'
                (client / '.minecraft').mkdir(parents=True)
                (client / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Fixture\n')
                (client / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
                ui = profile / 'webui/probe'
                ui.mkdir(parents=True)
                (ui / 'index.html').write_text('<!doctype html><title>Startup probe</title><script src="./probe.js"></script>')
                config = {'tag':tag, 'profile':profile.as_posix(), 'url':f'http://127.0.0.1:{server.server_port}/'}
                (ui / 'probe.js').write_text(PROBE.replace('__CONFIG__', json.dumps(config)), encoding='utf-8')

            # Check the native marker lookup, then exercise real NeoUI startup
            # without dismissing a warning on either marked test profile.
            marker_name = 'debug/__debug_type_0__'
            first_marker = profiles['first'] / marker_name
            first_marker.mkdir(parents=True)
            assert context(profiles['first'])['developerFullAccess'] is False
            first_marker.rmdir()
            assert context(profiles['first'])['developerFullAccess'] is False
            for profile in profiles.values():
                marker = profile / marker_name
                marker.parent.mkdir(exist_ok=True)
                marker.touch()
                marked = context(profile)
                assert marked['developerFullAccess'] == marked['developerBuild']

            first_context = context(profiles['first'])
            alias = context(environment=dict(env, LUNALAUNCHER_DATA_DIR=str(profiles['first'])))
            assert first_context == alias
            assert first_context != context(profiles['other'])
            print('PASS: explicit/environment paths resolve to the same native single-instance ID', flush=True)

            if os.name == 'nt':
                portable = root / 'portable'
                portable.mkdir()
                portable_cli = portable / 'lunalauncher-cli.exe'
                shutil.copy2(cli, portable_cli)
                portable_env = dict(env, PATH=str(cli.parent) + os.pathsep + env.get('PATH', ''),
                                    QT_PLUGIN_PATH=str(cli.parent))
                (portable / 'UserData').mkdir()
                assert Path(context(environment=portable_env, binary=portable_cli)['dataRoot']) == portable / 'UserData'
                (portable / 'UserData').rmdir()
                (portable / 'portable.txt').touch()
                assert Path(context(environment=portable_env, binary=portable_cli)['dataRoot']) == portable
                print('PASS: native portable UserData and portable.txt resolution', flush=True)

                data_marker = portable / '.luna-data-dir'
                data_marker.write_text(str(profiles['first']), encoding='utf-8')
                (portable / 'UserData').mkdir()
                assert context(environment=portable_env, binary=portable_cli) == first_context
                assert context(profiles['other'], environment=portable_env, binary=portable_cli) == context(profiles['other'])
                assert context(environment=dict(portable_env, LUNALAUNCHER_DATA_DIR=str(profiles['other'])), binary=portable_cli) == context(profiles['other'])
                data_marker.unlink()
                assert Path(context(environment=portable_env, binary=portable_cli)['dataRoot']) == portable / 'UserData'
                data_marker.write_text(str(profiles['first']), encoding='utf-8')
                print('PASS: custom install data overrides portable markers; explicit/environment paths win and clearing restores portable detection', flush=True)

            def start(tag, native_env=False, from_marker=False):
                current = dict(env, LUNA_WEB_UI='data/probe', WEBVIEW2_USER_DATA_FOLDER=str(root / ('webview-' + tag)))
                if from_marker:
                    current.update(LUNA_LAUNCHER_CLI=str(portable_cli), PATH=portable_env['PATH'], QT_PLUGIN_PATH=portable_env['QT_PLUGIN_PATH'])
                else:
                    current['LUNALAUNCHER_DATA_DIR' if native_env else 'LUNA_LAUNCHER_DATA'] = str(profiles[tag])
                process = subprocess.Popen([str(executable)], cwd=executable.parent, env=current)
                def stop():
                    if process.poll() is None:
                        if os.name == 'nt':
                            subprocess.run(['taskkill','/PID',str(process.pid),'/T','/F'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                        else:
                            process.terminate()
                        process.wait(timeout=15)
                cleanup.callback(stop)
                return process

            def stage(process, tag, name):
                def received():
                    try:
                        event = events.get_nowait()
                    except queue.Empty:
                        return False
                    if event['stage'] == 'error':
                        raise AssertionError(event)
                    assert event['tag'] == tag and event['stage'] == name, event
                    return True
                wait_until(received, process, f'{tag}: {name}')

            if os.name == 'nt':
                # Wait for the packaged SPA itself to request its startup data.
                # Forward stdin to the real CLI and leave stdout untouched.
                proxy = root / 'observe.py'
                proxy.write_text("""import json, os, subprocess, sys
from pathlib import Path
with subprocess.Popen([os.environ['TEST_CLI'], *sys.argv[1:]], stdin=subprocess.PIPE) as child:
    child.stdin.write(sys.stdin.buffer.read(1))
    child.stdin.flush()
    pending = {'instance.list', 'account.list', 'startup.status'}
    for line in sys.stdin.buffer:
        child.stdin.write(line)
        child.stdin.flush()
        if pending:
            pending.discard(json.loads(line).get('params', {}).get('operation'))
            if not pending:
                Path(os.environ['TEST_READY']).touch()
""")
                wrapper = root / 'observe.cmd'
                wrapper.write_text(f'@"{sys.executable}" -u "{proxy}" %*\n')
                ready = root / 'builtin-ready'
                preference = profiles['first'] / 'webui/selection.json'
                preference.write_text('{"selected":"builtin"}')
                stamp = preference.stat().st_mtime_ns
                builtin_env = dict(env, LUNA_LAUNCHER_CLI=str(wrapper), TEST_CLI=str(cli),
                                   TEST_READY=str(ready), LUNA_LAUNCHER_DATA=str(profiles['first']),
                                   WEBVIEW2_USER_DATA_FOLDER=str(root / 'webview-builtin'))
                builtin_env.pop('LUNA_NEO_THEME', None)
                process = subprocess.Popen([str(executable)], cwd=executable.parent, env=builtin_env)
                try:
                    wait_until(ready.exists, process, 'built-in homepage requests')
                    assert preference.stat().st_mtime_ns == stamp, 'Builtin startup rewrote selection.json'
                    print('PASS: built-in homepage requests without rewriting UI selection', flush=True)
                finally:
                    if process.poll() is None:
                        subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], stdout=subprocess.DEVNULL)
                        process.wait(timeout=15)

            first = start('first', from_marker=os.name == 'nt')
            stage(first, 'first', 'ready')
            if first_context['developerBuild']:
                print('PASS: developer marker allows NeoUI startup without a warning', flush=True)
            # The query must remain available while MCP owns the profile.
            assert context(profiles['first']) == first_context
            for native_env in (False, True):
                second = start('first', native_env=native_env)
                assert second.wait(timeout=20) == 0
                stage(first, 'first', 'activated')
            print('PASS: repeated launch exits successfully, activates original UI and preserves backend subscriptions', flush=True)

            other = start('other')
            stage(other, 'other', 'ready')
            assert first.poll() is None and other.poll() is None
            print('PASS: different data directories can run concurrently', flush=True)

            commands['first'] = 'close'
            assert first.wait(timeout=20) == 0
            reopened = start('first')
            stage(reopened, 'first', 'ready')
            print('PASS: closing and reopening releases both host and native backend ownership', flush=True)
            for tag, process in (('first', reopened), ('other', other)):
                commands[tag] = 'close'
                assert process.wait(timeout=20) == 0
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)


if __name__ == '__main__':
    main()
