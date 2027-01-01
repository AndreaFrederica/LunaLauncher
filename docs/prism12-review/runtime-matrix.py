"""Run identical local smoke fixtures on a disposable copy of a Windows install."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('install', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    results = {}
    with tempfile.TemporaryDirectory(prefix='luna-compare-') as temp:
        runtime = Path(temp) / 'runtime'
        shutil.copytree(args.install, runtime)
        exe = runtime / 'lunalauncher-cli.exe'
        dll = runtime / 'Luna.Download.dll'
        report = {'cli': digest(exe), 'dll': digest(dll), 'tests': results}
        for name in ('neo_launch_auth_regression', 'cache_artifacts_smoke', 'neo_log_upload_test',
                     'neo_restricted_downloads_test', 'verify_local_account_refresh', 'verify_skin_library',
                     'verify_library_download_patches', 'verify_import_progress_cancellation', 'verify_foreign_import',
                     'instance_export_smoke', 'external_instance_store_smoke', 'api_sidecar_smoke',
                     'legacy_jarmod_import_smoke', 'nested_pack_import_smoke', 'theme_system_smoke', 'theme_widgets_smoke'):
            script = ROOT / 'tests' / (name + '.py')
            if name in ('neo_launch_auth_regression', 'cache_artifacts_smoke'):
                params = [exe]
            elif name in ('neo_log_upload_test', 'neo_restricted_downloads_test'):
                params = [exe, runtime]
            else:
                params = ['--exe', exe]
            log = args.output / (name + '.log')
            with log.open('wb') as stream:
                status = subprocess.run([sys.executable, '-B', script, *params], cwd=ROOT,
                                        env={**os.environ, 'PYTHONUTF8': '1', 'PYTHONOPTIMIZE': '0'},
                                        stdout=stream, stderr=subprocess.STDOUT).returncode
            results[name] = {'exit': status, 'script': digest(script), 'log': digest(log)}
            print(name, status, flush=True)
            (args.output / 'results.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    return int(any(t['exit'] for t in results.values()))


if __name__ == '__main__':
    sys.exit(main())
