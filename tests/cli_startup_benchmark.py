# SPDX-License-Identifier: GPL-3.0-only
"""Compare the real NeoUI MCP handshake and first homepage requests, in ms."""
import argparse
import json
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import threading
import time


def measure(binary, root, count, setup, diagnostics, subscribe, warmup_ms=0, compact=False, home=False):
    requests = {1: 'instance.list', 2: 'account.list', 3: 'startup.status'}
    payload = b'+' + b''.join(json.dumps({
        'id': key, 'jsonrpc': '2.0', 'method': 'launcher/execute',
        'params': {'operation': op, 'parameters': {'home': True} if home and op == 'instance.list' else {}},
    }).encode() + bytes([10]) for key, op in requests.items())
    env = dict(os.environ, LUNA_DISABLE_BACKGROUND_DOWNLOADS='1')
    if diagnostics:
        env['LUNA_STARTUP_DIAGNOSTICS'] = '1'
    command = [binary, '--dir', root, '--print-startup-context', '--mcp']
    start = time.perf_counter()
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=None if diagnostics else subprocess.DEVNULL, env=env) as child:
        timer = threading.Timer(45, child.kill)
        timer.start()
        try:
            context = json.loads(child.stdout.readline())
            handshake = time.perf_counter()
            assert Path(context['dataRoot']) == root
            if warmup_ms:
                child.stdin.write(payload[:1])  # Complete arbitration before simulating WebView startup.
                child.stdin.flush()
                time.sleep(warmup_ms / 1000)
                payload = payload[1:]
            requested = time.perf_counter()
            child.stdin.write(payload)
            child.stdin.flush()
            for response in map(json.loads, child.stdout):
                key = response.get('id')
                if key not in requests:
                    continue
                assert response.get('result', {}).get('ok'), response
                if key == 1:
                    items = response['result']['data']
                    assert len(items) == count
                    assert all(item['minecraftVersion'] == '1.20.1' and item['loaderType'] == 'fabric'
                               and item['loaderVersion'] == '0.16.0' for item in items)
                if key == 3:
                    assert response['result']['data']['appearanceRequired'] == setup
                requests.pop(key)
                if not requests:
                    break
            end = time.perf_counter()
            assert not requests, requests
            if subscribe:
                child.stdin.write(json.dumps({'id': 4, 'jsonrpc': '2.0', 'method': 'launcher/execute',
                                              'params': {'operation': 'instance.changes.subscribe', 'parameters': {'progressive': True, 'preferred': items[-1]['reference']} if home else {}}}).encode() + bytes([10]))
                child.stdin.flush()
                subscription = next(msg for msg in map(json.loads, child.stdout) if msg.get('id') == 4)
                subscribed = time.perf_counter()
                assert subscription['result']['data']['subscriptionId']
                child.stdin.write(json.dumps({'id': 5, 'jsonrpc': '2.0', 'method': 'launcher/execute',
                                              'params': {'operation': 'instance.icons', 'parameters': {'compact': True} if compact else {}}}).encode() + bytes([10]))
                child.stdin.flush()
                data = next(msg for msg in map(json.loads, child.stdout) if msg.get('id') == 5)['result']['data']
                icons = data['icons']
                rendered = time.perf_counter()
                assert len(icons) == count and {item['id'] for item in icons} == {item['id'] for item in items}
                if compact:
                    assert len(data['images']) == 1 and data['images'][0].startswith('data:image/png;base64,')
                    assert all(row['imageIndex'] == 0 and 'dataUrl' not in row for row in icons)
                else:
                    assert all(item['dataUrl'].startswith('data:image/png;base64,') for item in icons)
            child.stdin.close()
            code = child.wait(timeout=20)
            assert code == 0, code
        finally:
            timer.cancel()
            if child.poll() is None:
                child.kill()
    times = [handshake-start, end-requested, end-start]
    if subscribe:
        times.extend([subscribed-end, subscribed-start, rendered-subscribed, rendered-start])
    return [round(t * 1000, 1) for t in times]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--runs', type=int, default=9)
    parser.add_argument('--instances', type=int, default=12)
    parser.add_argument('--first-run', action='store_true', help='Leave appearance and setup preferences unset')
    parser.add_argument('--diagnostics', action='store_true', help='Print backend timings on stderr, adds logging overhead')
    parser.add_argument('--subscribe', action='store_true', help='Also measure file subscriptions and the instance icon batch')
    parser.add_argument('--warmup-ms', type=int, default=0, help='Delay homepage requests after releasing the startup handshake')
    parser.add_argument('--compact', action='store_true', help='Require compact icon batches from both binaries')
    parser.add_argument('--home', action='store_true', help='Use cached summaries and progressive registration for the current binary only')
    args = parser.parse_args()
    if args.warmup_ms < 0 or (args.compact and not args.subscribe):
        parser.error('warmup must be nonnegative and compact requires --subscribe')
    if min(args.runs, args.instances) < 1:
        parser.error('runs and instances must be positive')
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp) / '启动 benchmark'
        root.mkdir()
        if not args.first_run:
            (root / 'lunalauncher.cfg').write_text(
                '[General]\nNeoUISetupComplete=true\nLanguage=zh_CN\nApplicationTheme=dark\nIconTheme=pe_colored\n')
        for app in ['MultiMC', 'PrismLauncher', 'PolyMC']:
            (root / (app + '_nomigrate.txt')).touch()
        for i in range(args.instances):
            folder = root / 'instances' / f'test-{i}'
            (folder / '.minecraft' / 'mods').mkdir(parents=True)
            (folder / 'instance.cfg').write_text(f'[General]\nInstanceType=OneSix\nname=Fixture-{i}\n')
            (folder / 'mmc-pack.json').write_text(json.dumps({'formatVersion': 1, 'components': [
                {'uid': 'net.minecraft', 'version': '1.20.1'},
                {'uid': 'net.fabricmc.fabric-loader', 'version': '0.16.0'},
            ]}))
        versions = {'baseline': args.baseline.resolve(), 'current': args.exe.resolve()}
        samples = {key: [] for key in versions}
        print('ms: handshake, request to all replies, total' + (', subscription, total with subscription, icons, overall' if args.subscribe else ''))
        for i in range(args.runs + 1):
            for key in (versions if i % 2 else reversed(versions)):
                row = measure(versions[key], root, args.instances, args.first_run, args.diagnostics, args.subscribe, args.warmup_ms, args.compact, args.home and key == 'current')
                print(i, key, row, flush=True)
                if i:
                    samples[key].append(row)
        for key, rows in samples.items():
            print(key, 'median', list(map(statistics.median, zip(*rows))))


if __name__ == '__main__':
    main()
