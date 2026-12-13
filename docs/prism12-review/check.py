import argparse
import csv
import subprocess
from collections import Counter
from pathlib import Path

root = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument('--ready', action='store_true')
parser.add_argument('--release', action='store_true')
parser.add_argument('--network', action='store_true', help='Check for retired network factories')
args = parser.parse_args()


def load(name, key):
    with (root / name).open(encoding='utf-8-sig', newline='') as stream:
        rows = list(csv.DictReader(stream))
    result = {row[key]: row for row in rows}
    if not rows or len(rows) != len(result) or any(None in r or None in r.values() for r in rows):
        raise SystemExit(f'Invalid or duplicate rows: {name}')
    return result


def delta(a, b):
    data = subprocess.check_output(['git', 'diff', '--no-renames', '--name-status', '-z', a, b], cwd=root.parents[1])
    items = data.decode().split('\0')[:-1]
    return dict(zip(items[1::2], items[::2]))


files = load('files.csv', '路径')
recheck = load('recheck.csv', '路径')
reports = {p.name: p.read_text(encoding='utf-8-sig') for p in root.glob('recheck*.md')}
if Counter(r['原决策'] for r in recheck.values()) != {'融合': 148, '保留': 61}:
    raise SystemExit('Recheck scope mismatch')
for path, row in recheck.items():
    if path not in files or path not in reports.get(row['报告'], ''):
        raise SystemExit(f'Missing recheck report: {path}')
print('Rechecked paths', len(recheck))
local = load('local.csv', '路径')
cases = load('cases.csv', '编号')
up = delta('9a9e8573a', '9e44e925e')
common = delta('194b72f18', '9e44e925e')
ours = delta('9a9e8573a', 'cb2a6215d')
patch = delta('9e44e925e', '9119acc19')
if set(files) != set(common) | set(up) | set(patch) or set(local) != set(ours):
    raise SystemExit('Path coverage mismatch')
for path, row in files.items():
    if [row[k] for k in ('11.0.0→12','11.0.2→12','11.0.2→Luna','12→维护')] != [d.get(path,'') for d in (common,up,ours,patch)]:
        raise SystemExit(f'Delta mismatch: {path}')
    if row['状态'] not in ('待审','关键点初审','已审') or set(row['用例'].split()) - cases.keys():
        raise SystemExit(f'Invalid review: {path}')
    if row['状态'] == '已审':
        if not row['审阅意见'] or not row['用例'] or row['决策'] not in ('移植','融合','重写','保留','不适用') or (path in patch and not row['维护意见']):
            raise SystemExit(f'Missing review evidence: {path}')
for path, row in local.items():
    if row['变更'] != ours[path] or (path in files) != (row['状态'] == '见主表') or row['状态'] not in ('见主表','待审','已审'):
        raise SystemExit(f'Invalid local review: {path}')
    if row['状态'] == '已审' and not row['影响及用例或不适用理由']:
        raise SystemExit(f'Missing local evidence: {path}')
for key, row in cases.items():
    if row['状态'] not in ('待测','基准完成','失败','通过') or (row['状态'] == '通过' and not (row['旧版基准'] and row['新版证据'])):
        raise SystemExit(f'Invalid case: {key}')
for name, table in [('Upstream',files),('Luna',local),('Cases',cases)]:
    print(name, len(table), dict(Counter(r['状态'] for r in table.values())))
if args.network or args.release:
    repo = root.parents[1]
    retired = ('Download', 'Upload', 'ApiDownload', 'ApiUpload', 'NetRequest')
    names = '(' + '|'.join(retired) + ')'
    pattern = (rf'\bNet::[[:space:]]*{names}\b|\b{names}::|\bnet/{names}\.(h|cpp)\b|'
               rf'\b(class|struct|using|namespace)[[:space:]]+{names}\b')
    result = subprocess.run(['git', 'grep', '--untracked', '-IlE', pattern, '--',
                             'launcher', 'tests', 'meson.build', 'meson', 'CMakeLists.txt'],
                            cwd=repo, capture_output=True, text=True)
    if result.returncode not in (0, 1):
        raise SystemExit(result.stderr)
    remaining = set(result.stdout.splitlines())
    for name in retired:
        for path in (repo / 'launcher/net').glob(name + '.*'):
            remaining.add(path.relative_to(repo).as_posix())
    if remaining:
        raise SystemExit(f'Retired network factory references: {len(remaining)}\n' + '\n'.join(sorted(remaining)))
if args.ready or args.release:
    if any(r['状态'] in ('待审','关键点初审') for t in (files,local) for r in t.values()) or any(not r['旧版基准'] for r in cases.values()):
        raise SystemExit('Review or baseline incomplete')
if args.release and (any(r['状态'] != '通过' for r in cases.values()) or any(not r['实施记录'] or not r['验证证据'] for r in files.values())):
    raise SystemExit('Implementation or verification incomplete')
