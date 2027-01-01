# SPDX-License-Identifier: GPL-3.0-only
"""Check the Windows updater without installing anything. Opt into live GitHub with --online."""
import argparse
import json
import shutil
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import unittest

from api_sidecar_smoke import Sidecar


class UpdaterWebSmoke(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='luna-updater-web-')
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for name in ('PrismLauncher', 'PolyMC', 'MultiMC'):
            (self.root / f'{name}_nomigrate.txt').touch()
        self.config = self.root / 'lunalauncher.cfg'

    def configure(self, mode, port=8080):
        self.config.write_text(f'[General]\nConfigVersion=1.3\nProxyType={mode}\nProxyAddr=127.0.0.1\nProxyPort={port}\n', encoding='utf-8')

    def updater(self, *args, version='1.0.0', expected=0):
        result = subprocess.run([str(OPTIONS.exe), '--dir', str(self.root), '--debug', '--prism-version', version, *args],
                                cwd=self.root, env={**os.environ, 'QT_QPA_PLATFORM': 'offscreen'},
                                capture_output=True, encoding='utf-8', timeout=65)
        self.assertEqual(result.returncode, expected, result.stderr[-1000:])
        self.assertNotIn('api.github.com', result.stderr)
        return result

    def test_proxy_failure_does_not_fall_back_to_direct(self):
        with socket.socket() as guard:
            guard.bind(('127.0.0.1', 0))
            self.configure('Default')
            client = Sidecar(OPTIONS.exe.with_name('lunalauncher-cli.exe'), self.root)
            self.addCleanup(client.close)
            for key, value in [('ProxyAddr', '127.0.0.1'), ('ProxyPort', guard.getsockname()[1]), ('ProxyType', 'HTTP')]:
                client.ok('settings.set', scope='launcher', key=key, value=value)
            result = client.execute('launcher.update.check')
            self.assertFalse(result['ok'])
            self.assertIn('Update check failed', result['error'])
            self.assertNotIn('GitHub Web GET', result['error'])
            self.assertNotIn('\n', result['error'])
            self.assertTrue(any('Updater proxy mode: "HTTP"' in p.read_text(encoding='utf-8', errors='replace')
                                for p in (self.root / 'logs').glob('*Updater*log')))

    def test_requires_adjacent_download_library(self):
        # No fallback to another launcher's DLL on PATH, or to a built-in HTTP stack.
        isolated = self.root / OPTIONS.exe.name
        shutil.copy2(OPTIONS.exe, isolated)
        result = subprocess.run([isolated, '--check-only', '--dir', self.root], cwd=OPTIONS.exe.parent,
                                capture_output=True, encoding='utf-8', timeout=10)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn('Luna.Download.dll', result.stderr)
        self.assertNotIn('GitHub Web GET', result.stderr)

    def test_invalid_proxy(self):
        self.configure('SOCKS5', 65536)
        failed = self.updater('--check-only', expected=1)
        self.assertIn('Invalid launcher proxy', failed.stderr)
        self.assertNotIn('GitHub Web GET', failed.stderr)

    def test_live_web(self):
        if not OPTIONS.online:
            self.skipTest('pass --online to query GitHub Releases')
        self.configure(OPTIONS.proxy, OPTIONS.port)
        current = self.updater('--check-only', version='999.0.0')
        self.assertIn('/releases/latest/download/windows-', current.stderr)
        self.assertEqual(current.stderr.count('GitHub Web GET'), 1)
        latest = self.updater('--check-only', expected=100)
        tag = latest.stdout.splitlines()[1].removeprefix('Version: ')
        self.assertTrue(tag)
        self.assertRegex(latest.stdout, r'TimeStamp: \d{4}-')
        preview = self.updater('--pre-release', '--check-only', expected=100)
        self.assertIn('Version: ', preview.stdout)
        for flags in ([], ['--pre-release']):
            rows = json.loads(self.updater('--json-releases', *flags).stdout)
            tags = {row['versionTag'] for row in rows}
            self.assertEqual(len(tags), len(rows))
            self.assertIn(tag, tags)
            for row in rows:
                self.assertTrue(flags or not row['prerelease'])
                for asset in row['assets']:
                    self.assertGreater(asset['size'], 0)
                    self.assertTrue(asset['url'].startswith('https://github.com/'))
                    self.assertIn('/releases/download/' + row['versionTag'] + '/', asset['url'])
        # --check-only exits before package download or installation.
        older = next((row for row in reversed(rows) if row['prerelease']), None)
        if older:
            selected = self.updater('--check-only', '--pre-release', '--install-version', older['versionTag'], expected=100)
            self.assertIn('Version: ' + older['versionTag'], selected.stdout)
            self.updater('--check-only', '--install-version', older['versionTag'], expected=1)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=Path('install-webui-release/lunalauncher_updater.exe'))
    parser.add_argument('--online', action='store_true')
    parser.add_argument('--proxy', choices=['Default', 'HTTP', 'SOCKS5', 'None'], default='Default')
    parser.add_argument('--port', type=int, default=8080)
    OPTIONS, remaining = parser.parse_known_args()
    OPTIONS.exe = OPTIONS.exe.resolve(strict=True)
    unittest.main(argv=[__file__, *remaining], verbosity=2)
