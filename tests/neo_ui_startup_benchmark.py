# SPDX-License-Identifier: MPL-2.0
"""Measure desktop startup in a temporary profile.

Use --builtin --baseline-exe OLD.exe --exe NEW.exe on Windows for the
embedded UI (requires websocket-client). External SPA timing starts at the
head script, embedded timing at navigation. Compare only within one mode.
"""
import argparse
import ctypes
import http.client
from contextlib import ExitStack
import json
import os
from pathlib import Path
import queue
import shutil
import socket
import statistics
import subprocess
import tempfile
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PROBE = r'''
const start = START_TIME;
const stats = {start};
const tick = () => {
  const app = document.querySelector('#q-app');
  if (!stats.shell && app?.querySelector('.system-bar')) stats.shell = Date.now();
  const item = app?.querySelector('.pcl-home-instance.active');
  if (!item?.textContent.includes('StartupFixture') || !item.offsetWidth || !app.querySelector('.system-bar-pcl-tabs button:nth-of-type(2):enabled')) return requestAnimationFrame(tick);
  if (WAIT_LAUNCH) {
    const launch = app.querySelector('.pcl-classic-nav__actions > button:first-child:enabled, .pcl-launch-button[data-launch-state="launch"]:enabled');
    const account = app.querySelector('.pcl-classic-nav__account-copy strong, .pcl-login-slot__copy strong');
    if (!launch?.offsetWidth || account?.textContent?.trim() !== 'StartupOffline') return requestAnimationFrame(tick);
  }
  stats.rows = Date.now();
  requestAnimationFrame(async () => {
    stats.ready = Date.now();
    stats.nodes = document.getElementsByTagName('*').length;
    stats.js = performance.getEntriesByType('resource').filter(e=>e.name.endsWith('.js')).length;
    if (WAIT_ICONS) {
      const deadline = Date.now() + 15000;
      while (Date.now() < deadline) {
        const viewport = app.querySelector('.pcl-home-instance-groups');
        const bounds = viewport?.getBoundingClientRect();
        const rows = [...app.querySelectorAll('.pcl-home-instance')].filter(row => {
          const rect = row.getBoundingClientRect();
          return bounds && rect.bottom > bounds.top && rect.top < bounds.bottom;
        });
        if (rows.length && rows.every(row => {
          const img = row.querySelector('.pcl-home-instance__icon-wrap > img');
          return img?.complete && img.naturalWidth > 0;
        })) {
          stats.icons = Date.now();
          break;
        }
        await new Promise(requestAnimationFrame);
      }
    }
    REPORT_STATS
  });
};
requestAnimationFrame(tick);
'''


def first_window(process, start):
    """Time to a visible top-level window, not to rendered page content."""
    from ctypes import wintypes as win
    user = ctypes.windll.user32
    owner = win.DWORD()
    window_class = ctypes.create_unicode_buffer(128)
    visible = False

    @ctypes.WINFUNCTYPE(win.BOOL, win.HWND, win.LPARAM)
    def visit(handle, _):
        nonlocal visible
        user.GetWindowThreadProcessId(win.HWND(handle), ctypes.byref(owner))
        if owner.value == process.pid and user.IsWindowVisible(win.HWND(handle)):
            user.GetClassNameW(win.HWND(handle), window_class, len(window_class))
            if window_class.value != 'Tauri Window':
                return True
            visible = True
            return False
        return True

    while process.poll() is None and time.time_ns() // 1_000_000 - start < 15000:
        user.EnumWindows(visit, 0)
        if visible:
            return time.time_ns() // 1_000_000 - start
        time.sleep(.025)
    raise RuntimeError('No visible native launcher window')


def builtin_stats(port, wait_icons, wait_launch=False):
    """Attach only to the temporary WebView2 profile. Requires websocket-client."""
    import websocket
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        try:
            with urllib.request.urlopen(f'http://127.0.0.1:{port}/json/list', timeout=1) as response:
                pages = json.load(response)
            page = next(p for p in pages if p['url'].startswith('http://tauri.localhost/')
                        and 'bootstrap' not in p['url'])
            break
        except (OSError, http.client.HTTPException, StopIteration):
            time.sleep(.02)
    else:
        raise TimeoutError('No built-in WebView2 page')
    ws = websocket.create_connection(page['webSocketDebuggerUrl'], suppress_origin=True, timeout=40)
    try:
        probe = PROBE.replace('WAIT_LAUNCH', json.dumps(wait_launch)).replace('WAIT_ICONS', json.dumps(wait_icons)).replace('START_TIME', 'Math.round(performance.timeOrigin)').replace('REPORT_STATS', '''
          const paint = performance.getEntriesByName('first-contentful-paint')[0];
          if (paint) stats.paint = stats.start + Math.round(paint.startTime);
          const home = performance.getEntriesByType('resource').filter(e => e.name.includes('/assets/neo-home-'));
          stats.home_requests = home.length;
          if (home.length) stats.home_end = Math.round(Math.max(...home.map(e => e.responseEnd)));
          setTimeout(() => window.__TAURI__.window.getCurrentWindow().close(), 100);
          resolve(stats);''')
        # The target can appear before WebView2 switches from about:blank to
        # the first document. Retry if navigation disposed that early context.
        while True:
            ws.send(json.dumps(dict(id=1, method='Runtime.evaluate', params=dict(
                expression='new Promise(resolve=>{' + probe + '})', awaitPromise=True, returnByValue=True))))
            reply = json.loads(ws.recv())
            while reply.get('id') != 1:
                reply = json.loads(ws.recv())
            if 'error' not in reply:
                break
            if time.monotonic() >= deadline or 'context' not in reply['error']['message'].lower():
                raise RuntimeError(reply)
            time.sleep(.02)
        stats = reply['result']['result']['value']
        return stats
    finally:
        ws.close(timeout=1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--spa', type=Path, default=Path('neo-ui/dist/spa'))
    parser.add_argument('--baseline', type=Path, help='Alternate with an earlier exported SPA')
    parser.add_argument('--builtin', action='store_true', help='Measure embedded Windows UI from navigation start via CDP')
    parser.add_argument('--baseline-exe', type=Path)
    parser.add_argument('--cli', type=Path, help='Override the CLI for both runs')
    parser.add_argument('--baseline-cli', type=Path, help='Alternate CLI with the same host and SPA')
    parser.add_argument('--icons', action='store_true', help='Wait for the visible list icons to decode after recording readiness')
    parser.add_argument('--launch-ready', action='store_true', help='Require an offline fixture account and a visible enabled launch button')
    parser.add_argument('--webview-timing', action='store_true', help='Print native host timing markers on stderr')
    parser.add_argument('--runs', type=int, default=5)
    parser.add_argument('--instances', type=int, default=12)
    args = parser.parse_args()
    if args.builtin and (args.baseline or os.name != 'nt'):
        parser.error('--builtin requires Windows and compares executables, not --baseline SPA directories')
    if min(args.runs, args.instances) < 1:
        parser.error('runs and instances must be positive')
    exe = args.exe.resolve()
    events = queue.Queue()
    class Receiver(BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def do_POST(self):
            events.put(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
            self.send_response(200)
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
    with ExitStack() as stack:
        temp = stack.enter_context(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        server = stack.enter_context(ThreadingHTTPServer(('127.0.0.1', 0), Receiver))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        stack.callback(server.shutdown)
        root = Path(temp)
        builds = {'current': args.spa}
        if args.baseline or args.baseline_exe or args.baseline_cli:
            builds['baseline'] = args.baseline or args.spa
        (root/'webui').mkdir()
        for name, spa in builds.items():
            if args.builtin: continue
            ui = root / 'webui' / name
            shutil.copytree(spa, ui)
            index = ui / 'index.html'
            html = index.read_text(encoding='utf8').replace('<head>', '<head><script src="./probe.js"></script>')
            index.write_text(html, encoding='utf8')
            report = f"""await fetch('http://127.0.0.1:{server.server_port}/',
              {{method:'POST',body:JSON.stringify(stats)}});
              await window.__TAURI__.window.getCurrentWindow().close();"""
            probe = PROBE.replace('WAIT_LAUNCH', json.dumps(args.launch_ready)).replace('WAIT_ICONS', json.dumps(args.icons)).replace('START_TIME', 'Date.now()')
            (ui/'probe.js').write_text(probe.replace('REPORT_STATS', report), encoding='utf8')
        (root/'webui/neo-ui-preferences.json').write_text(json.dumps({'shell':'pcl','theme':'dark','pclStylePreset':'luna-neo'}))
        (root/'lunalauncher.cfg').write_text('[General]\nNeoUISetupComplete=true\nLanguage=zh_CN\nApplicationTheme=dark\nIconTheme=pe_colored\n')
        if args.launch_ready:
            account = {'type': 'Offline', 'active': True, 'profile': {
                'id': '22345678901234567890123456789012', 'name': 'StartupOffline', 'skin': {'id': '', 'url': '', 'variant': ''}, 'capes': []}}
            (root/'accounts.json').write_text(json.dumps({'formatVersion': 3, 'accounts': [account]}))
        for name in ['MultiMC','PrismLauncher','PolyMC']:
            (root/(name+'_nomigrate.txt')).touch()
        for i in range(args.instances):
            instance = root/'instances'/f'fixture-{i}'
            (instance/'.minecraft'/'mods').mkdir(parents=True)
            (instance/'instance.cfg').write_text(f'[General]\nInstanceType=OneSix\nname=StartupFixture-{i}\n')
            (instance/'mmc-pack.json').write_text(json.dumps({'formatVersion': 1, 'components': [
                {'uid': 'net.minecraft', 'version': '1.20.1'},
                {'uid': 'net.fabricmc.fabric-loader', 'version': '0.16.0'},
            ]}))
        env = dict(os.environ, LUNA_LAUNCHER_DATA=str(root), LUNA_DISABLE_BACKGROUND_DOWNLOADS='1')
        if args.webview_timing:
            env['LUNA_WEBVIEW_TIMING'] = '1'
        results = {name: [] for name in builds}
        for i in range(args.runs+1):
            for name in (builds if i % 2 else reversed(builds)):
                binary = args.baseline_exe.resolve() if name == 'baseline' and args.baseline_exe else exe
                cli = args.baseline_cli if name == 'baseline' and args.baseline_cli else args.cli
                # Separate WebView2 browser profiles: a previous host may still be
                # shutting down after its window and main process have exited.
                env['WEBVIEW2_USER_DATA_FOLDER'] = str(root / ('webview-' + name))
                env['LUNA_LAUNCHER_CLI'] = str(cli.resolve() if cli else exe.with_name('lunalauncher-cli.exe'))
                if args.builtin:
                    env.pop('LUNA_WEB_UI', None)
                    with socket.socket() as sock:
                        sock.bind(('127.0.0.1', 0))
                        port = sock.getsockname()[1]
                    env['WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS'] = f'--remote-debugging-port={port}'
                else:
                    env['LUNA_WEB_UI'] = 'data/' + name
                    (root/'webui/selection.json').write_text(json.dumps({'selected': env['LUNA_WEB_UI']}))
                start = time.time_ns() // 1000000
                with subprocess.Popen([str(binary)],cwd=binary.parent,env=env,stdout=subprocess.DEVNULL,stderr=None if args.webview_timing else subprocess.DEVNULL) as process:
                    try:
                        window = first_window(process, start) if os.name == 'nt' else None
                        stats = builtin_stats(port, args.icons, args.launch_ready) if args.builtin else events.get(timeout=45)
                        row = {key:stats[key]-start for key in ('start','shell','rows','ready')}
                        if window is not None:
                            row['window'] = window
                            row['window_to_start'] = row['start'] - window
                        if args.builtin:
                            row['paint'] = stats['paint'] - start if 'paint' in stats else None
                            row['home_requests'] = stats['home_requests']
                            row['home_end'] = stats.get('home_end')  # Relative to navigation.
                        if args.icons:
                            if 'icons' not in stats:
                                raise TimeoutError('List icons failed to load')
                            row['icons'] = stats['icons'] - start
                        row.update(frontend=row['ready']-row['start'], nodes=stats['nodes'], js=stats['js'])
                        print(i, name, row, flush=True)
                        if i: results[name].append(row)
                        process.wait(timeout=40)
                    finally:
                        if process.poll() is None: process.kill()
                time.sleep(.4)
        for name, samples in results.items():
            medians = {}
            for key in samples[0]:
                values = [row[key] for row in samples if row[key] is not None]
                medians[key] = statistics.median(values) if values else None
            print(name, 'median', medians)

if __name__ == '__main__':
    main()
