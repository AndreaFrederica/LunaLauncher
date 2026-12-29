# SPDX-License-Identifier: MPL-2.0
"""Trace Windows WebView2 startup without the DevTools port (requires psutil).

Run with --exe PATH/TO/luna-neo-ui.exe. Uses temporary browser and launcher
profiles and closes only the spawned host's window. Browser, renderer and
gpu-process times are ms from process creation, host marks are ms from main.
"""
import argparse
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import statistics
import subprocess
import tempfile
import threading
import time


def trace(exe, cli, root, skip_warmup):
    import psutil
    env = dict(os.environ, LUNA_WEBVIEW_TIMING='1', LUNA_LAUNCHER_DATA=str(root),
               LUNA_LAUNCHER_CLI=str(cli), WEBVIEW2_USER_DATA_FOLDER=str(root / 'webview'),
               LUNA_DISABLE_BACKGROUND_DOWNLOADS='1')
    for key in ('LUNA_WEB_UI', 'LUNA_NEO_THEME', 'LUNA_NEO_DEVTOOLS', 'WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS',
                'LUNA_SKIP_WEBVIEW_WARMUP'):
        env.pop(key, None)
    if skip_warmup:
        env['LUNA_SKIP_WEBVIEW_WARMUP'] = '1'
    stages = {'asset_hits': 0}
    done = threading.Event()
    with subprocess.Popen([exe], cwd=exe.parent, env=env, stderr=subprocess.PIPE,
                          stdout=subprocess.DEVNULL) as host:
        def collect():
            for line in host.stderr:
                fields = line.decode(errors='replace').split()
                if len(fields) == 3 and fields[0] == '[webview-startup]' and fields[2].isdigit():
                    if fields[1] == 'asset_hit':
                        stages['asset_hits'] += 1
                    else:
                        stages.setdefault(fields[1], round(int(fields[2])/1000, 1))
                    if 'document_loaded' in stages and 'icons_received' in stages:
                        done.set()
                elif fields and fields[0] == '[webview-navigation-ms]':
                    print(line.decode().strip(), flush=True)
            done.set()
        reader = threading.Thread(target=collect, daemon=True)
        reader.start()
        try:
            if not done.wait(45) or 'icons_received' not in stages or 'document_loaded' not in stages:
                raise RuntimeError(f'Missing WebView startup markers: {stages}')
            # Read process creation timestamps after startup to avoid polling while the browser starts.
            parent = psutil.Process(host.pid)
            for child in parent.children(recursive=True):
                try:
                    if child.name().lower() != 'msedgewebview2.exe':
                        continue
                    kind = next((a[7:] for a in child.cmdline() if a.startswith('--type=')), 'browser')
                    if kind in ('browser', 'renderer', 'gpu-process'):
                        ms = round((child.create_time() - parent.create_time())*1000, 1)
                        stages[kind] = min(stages.get(kind, ms), ms)
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    continue
        finally:
            # Let the delayed editor prewarm finish before testing clean shutdown.
            time.sleep(2)
            user = ctypes.windll.user32
            posted = []
            @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
            def close_main(hwnd, _):
                owner = wintypes.DWORD()
                user.GetWindowThreadProcessId(wintypes.HWND(hwnd), ctypes.byref(owner))
                if owner.value == host.pid and user.IsWindowVisible(wintypes.HWND(hwnd)):
                    cls = ctypes.create_unicode_buffer(128)
                    user.GetClassNameW(wintypes.HWND(hwnd), cls, len(cls))
                    # Never close Tao's event target or the single-instance window.
                    if cls.value != 'Tauri Window':
                        return True
                    if user.PostMessageW(wintypes.HWND(hwnd), 0x10, 0, 0):
                        posted.append(hwnd)
                return True
            if host.poll() is None:
                user.EnumWindows(close_main, 0)
                try:
                    host.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    host.kill()
                    host.wait()
                    raise RuntimeError(f'Host close timed out, WM_CLOSE sent to {posted}, markers {stages}')
            reader.join(2)
        if host.returncode:
            raise RuntimeError(f'Host exited with {host.returncode}, markers {stages}')
    return stages


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', required=True, type=Path)
    parser.add_argument('--cli', type=Path)
    parser.add_argument('--runs', type=int, default=3)
    parser.add_argument('--compare', action='store_true', help='Alternate with first-load asset warmup disabled')
    args = parser.parse_args()
    if os.name != 'nt' or args.runs < 1:
        parser.error('Requires Windows and at least one run')
    exe = args.exe.resolve(strict=True)
    cli = (args.cli or exe.with_name('lunalauncher-cli.exe')).resolve(strict=True)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        root = Path(tmp)
        (root/'webui').mkdir()
        (root/'webui/neo-ui-preferences.json').write_text('{"shell":"pcl","theme":"dark"}')
        (root/'lunalauncher.cfg').write_text('[General]\nNeoUISetupComplete=true\nLanguage=zh_CN\n')
        for app in ('PrismLauncher', 'MultiMC', 'PolyMC'):
            (root/(app+'_nomigrate.txt')).touch()
        folder = root/'instances/fixture'
        (folder/'.minecraft/mods').mkdir(parents=True)
        (folder/'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=Fixture\n')
        (folder/'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
        samples = {'warm': []}
        if args.compare:
            samples['ordinary'] = []
        for i in range(args.runs+1):
            for mode in (samples if i % 2 else reversed(samples)):
                row = trace(exe, cli, root, mode == 'ordinary')
                print(i, mode, row, flush=True)
                if i:
                    samples[mode].append(row)
                time.sleep(.6)
        for name, rows in samples.items():
            print(name, 'median', {k: statistics.median(r[k] for r in rows if k in r) for k in rows[0]})


if __name__ == '__main__':
    main()
