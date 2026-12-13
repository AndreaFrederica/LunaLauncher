"""Validate the local Windows release against recorded independent test runs."""
import csv
import hashlib
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BUILD = ROOT / 'build-meson-release'
CLASSIC = ROOT / 'install-release'
NEO = ROOT / 'install-webui-release'


def sha(path):
    with path.open('rb') as file:
        return hashlib.file_digest(file, 'sha256').hexdigest()


def read(name):
    return json.loads((HERE / name).read_text(encoding='utf8'))


def main():
    if not __debug__:
        sys.exit('Run with assertions enabled')
    manifest = read('compact12.json')
    sandbox = read('p07-sandbox-compact-results.json')
    artifact, = manifest['package']['artifacts']
    package = BUILD / 'compact12' / artifact['asset']
    assert sha(package) == artifact['sha256'] == sandbox['inputs']['hashes']['installer.exe']
    assert package.stat().st_size == artifact['size'] and artifact['neoUi']
    assert all(sandbox['inputs']['packageChecks'].values())
    assert all(sandbox['summary'][key] for key in ('P07', 'B02_windows_checks', 'fullCompactChecked'))
    assert sandbox['guest']['complete'] and all(sandbox['guest']['protocol'].values()) and all(sandbox['guest']['brand'].values())
    assert manifest['repairedNeoSmoke'] and manifest['repair'] == manifest['upgrade']
    for key, value in manifest['before'].items():
        assert manifest['repair'][key] == value
    for name, digest in manifest['upgrade']['hashes'].items():
        assert sha(NEO / name) == digest, name
    assert sha(NEO / 'lunalauncher.exe') == sandbox['inputs']['referenceLauncher']
    staged = ROOT / 'build-meson-webui-release/neo-ui/frontend-stage/neo-ui'
    frontend = [p for p in (ROOT/'neo-ui/src').rglob('*') if p.is_file()]
    assert frontend and all(sha(p) == sha(staged / p.relative_to(ROOT / 'neo-ui')) for p in frontend)
    runtime = read('runtime-new.json')
    assert sha(CLASSIC / 'lunalauncher-cli.exe') == runtime['cli'] == read('t03-new.json')['lunalauncher-cli.exe']
    assert sha(CLASSIC / 'lunalauncher.exe') == read('p07-peer.json')['sha256'] == read('t03-new.json')['lunalauncher.exe']
    assert len(runtime['tests']) == 16 and all(t['exit'] == 0 for t in runtime['tests'].values())
    assert not read('b02-results.json')['findings']
    assert not read('b02-results.json')['worktree']['unexpected']
    for mode in ('cold', 'warm'):
        calls = read('p07-peer.json')[mode]
        for suffix in ('', '/version'):
            assert calls.count('/v2/project/' + mode + '77' + suffix) == 1
    with (HERE / 'final-dpi.csv').open(encoding='utf8') as table:
        shots = list(csv.DictReader(table))
    assert len(shots) == 378 and all(sha(BUILD / 'scale-rc' / p['snapshot']) == p['sha256'] for p in shots)
    for path, pattern, count in [('complete-classic.txt',r'^PASS   :',333),('final-suite.txt',r'LunaLauncher:\w+ +OK',39),('final-u01.txt',r'^ok \d+ - ',33)]:
        assert len(re.findall(pattern,(HERE/path).read_text('utf8'),re.M)) == count, path
    with (HERE/'final-links.csv').open(encoding='utf8') as table:
        links = list(csv.DictReader(table))
    assert len(links) == len({x['target'] for x in links}) == 35
    assert all(int(a['end_ms']) <= int(b['start_ms']) for a,b in zip(links,links[1:]))
    print('Windows artifact checks passed', package.name, sha(package), 'frontend files',len(frontend))


if __name__ == '__main__':
    main()
