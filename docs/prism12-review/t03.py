"""T03: python -B docs/prism12-review/t03.py new|old (Windows)."""
from contextlib import contextmanager
import hashlib, json, os, shutil, subprocess, sys, tempfile, time
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from api_sidecar_smoke import Sidecar


def task(s):
    r = s.call('launcher/execute', {'operation':'neo.task.start', 'parameters':{
        'operation':'account.refresh', 'parameters':{'account':'T03_nonexistent'}}})
    assert r['ok'], r
    t = r['data']
    deadline = time.monotonic() + 10
    while t['state'] not in ('failed','succeeded','cancelled'):
        assert time.monotonic() < deadline, t
        time.sleep(.005)
        t = s.ok('neo.task.status', taskId=t['taskId'])
    assert t['state'] == 'failed', t
    return t['taskId']


def subscribe(s, **params):
    return s.ok('neo.task.subscribe', **params)['subscriptionId']


def page(s, sid, after=0, limit=64):
    p = s.ok('event.poll', subscriptionId=sid, after=after, limit=limit)
    events = p['events']
    assert p['subscriptionId'] == sid and len(events) <= limit
    for i, e in enumerate(events, 1):
        assert e['subscriptionId'] == sid and e['kind'] == 'task.snapshot'
        assert e['sequence'] == after + p['dropped'] + i
    assert p['nextCursor'] == (events[-1]['sequence'] if events else after)
    return p


def push(s, sid, expected):
    got = []
    while len(got) < len(expected):
        p = s.receive(lambda m: m.get('method') == 'launcher/stream' and
                      m['params']['subscriptionId'] == sid, 5)['params']
        assert not p['dropped'] and p['events']
        got.extend(p['events'])
        assert p['nextCursor'] == got[-1]['sequence']
    assert got == expected


def remove(s, sid):
    for first in (True, False):
        assert bool(s.ok('event.unsubscribe', subscriptionId=sid)['removed']) == first
    assert not s.execute('event.poll', subscriptionId=sid)['ok']


def exercise(s, report):
    first = task(s)
    a, b, filtered = subscribe(s), subscribe(s), subscribe(s, taskId=first)
    assert len({a,b,filtered}) == 3
    initial = page(s,a)
    listed = s.ok('neo.task.list')['tasks']
    assert len(listed) == 1 and listed[0]['taskId'] == first
    base = initial['nextCursor']
    assert not initial['dropped'] and base in (0,1)
    if base: assert initial['events'][0]['task']['taskId'] == first
    report.update(listed=len(listed), initial=base)
    second = task(s)
    delta = page(s,a,base)
    assert delta['events'] and not delta['hasMore'] and not delta['dropped']
    assert all(e['task']['taskId'] == second for e in delta['events'])
    states = [e['task']['state'] for e in delta['events']]
    assert states[-1] == 'failed' and states.count('failed') == 1
    full = initial['events'] + delta['events']
    assert page(s,a)['events'] == full
    assert page(s,a,delta['nextCursor'])['events'] == []
    other = page(s,b)['events']
    assert [e['task'] for e in other] == [e['task'] for e in full]
    push(s,a,full)
    push(s,b,other)
    matches = page(s,filtered)['events']
    assert all(e['task']['taskId'] == first for e in matches)
    report['filtered_initial'] = len(matches)
    remove(s,filtered)
    assert not s.execute('event.poll', subscriptionId=a, after=len(full)+1)['ok']
    report.update(delta=states, push_matches_poll=True, filtered=True)
    print(report, flush=True)
    # A advances on every task. B stays at 1; also replay A with a stale cursor.
    cursor = len(full)
    count = 0
    while cursor < 560:
        tid = task(s)
        batch = page(s,a,cursor)
        assert not batch['dropped'] and not batch['hasMore'] and batch['events']
        assert all(e['task']['taskId'] == tid for e in batch['events'])
        assert batch['events'][-1]['task']['state'] == 'failed'
        cursor = batch['nextCursor']
        count += 1
    slow = page(s,b,1,7)
    assert slow['dropped'] > 0 and slow['hasMore']
    assert page(s,a,1,7)['dropped'] == slow['dropped']
    assert page(s,b,0,7)['dropped'] == slow['dropped'] + 1
    assert page(s,b,1,7) == slow
    pos, sizes = 1, []
    while pos < cursor:
        p = page(s,b,pos,7)
        assert p['events'] and p['dropped'] == (slow['dropped'] if pos == 1 else 0)
        pos = p['nextCursor']
        sizes.append(len(p['events']))
        assert p['hasMore'] == (pos < cursor)
    assert pos == cursor and sum(sizes) + slow['dropped'] == cursor - 1
    assert page(s,b,cursor)['events'] == []
    remove(s,a)
    task(s)
    assert page(s,b,cursor)['events']
    remove(s,b)
    assert not s.ok('event.subscriptions')
    report.update(extra_tasks=count, final_sequence=cursor, dropped_after_1=slow['dropped'],
                  retained=sum(sizes), limit=7, pages=len(sizes), last_page=sizes[-1], unsubscribe=True)


def active(s, root, report):
    # Local zip shape from tests/verify_import_progress_cancellation.py.
    source = root / 't03.zip'
    prefix = '.minecraft/versions/Custom/'
    with zipfile.ZipFile(source, 'w') as z:
        z.writestr(prefix+'Custom.json', json.dumps(dict(id='Custom', minecraftVersion='1.20.1',
                   mainClass='example.Main', javaVersion={'majorVersion':17}, libraries=[])))
        z.writestr(prefix+'Custom.jar', b'fixture')
        for i in range(2500):
            z.writestr(prefix+f'config/file-{i}.cfg', b't03=true')
    s.ok('instance-store.add', id='t03', name='t03', path=str(root/'store'), format='prism',
         enabled=True, writable=True)
    result = s.call('launcher/execute', {'operation':'neo.task.start', 'parameters':{
        'operation':'instance.import', 'parameters':dict(source=str(source), name='T03',
        targetFormat='prism', targetStoreId='t03')}})
    assert result['ok'], result
    tid = result['data']['taskId']
    before = s.ok('neo.task.status', taskId=tid)
    sid = subscribe(s, taskId=tid)
    events = page(s,sid)['events']
    after = s.ok('neo.task.status', taskId=tid)
    assert before['state'] == after['state'] == 'running'
    assert all(e['task']['taskId'] == tid for e in events)
    report['running_first_poll'] = len(events)
    # Progress during subscribe can make a nonempty first poll ambiguous.
    report['running_status_bracket'] = [before['state'], after['state']]
    s.ok('neo.task.cancel',taskId=tid)
    deadline = time.monotonic()+30
    while not s.ok('neo.task.status',taskId=tid)['finished']:
        assert time.monotonic() < deadline
        time.sleep(.05)
    assert page(s,sid)['events']
    remove(s,sid)


@contextmanager
def attached(exe, profile):
    deadline = time.monotonic()+20
    while True:
        s = Sidecar(exe, profile)
        try:
            assert s.call('ping') == {}
            assert not s.ok('startup.status')['headless']
            break
        except AssertionError:
            if s.process.poll() is None: s.process.kill()
            s.process.wait()
            if time.monotonic() > deadline: raise
            time.sleep(.15)
    try: yield s
    finally: s.close()


def classic(exe, profile, report):
    host = subprocess.Popen([exe.with_name('lunalauncher.exe'),'--dir',profile], cwd=exe.parent,
        env={**os.environ,'QT_QPA_PLATFORM':'offscreen'}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        deadline = time.monotonic()+30
        while not (profile/'logs').is_dir():
            assert host.poll() is None and time.monotonic() < deadline
            time.sleep(.05)
        with attached(exe,profile) as a:
            tid = task(a)
            old = subscribe(a)
            replay = page(a,old)['nextCursor']
            b = Sidecar(exe,profile)
            try:
                assert b.call('ping') == {}
                report['second_client_ping'] = True
                report['second_headless'] = b.ok('startup.status')['headless']
                assert report['second_headless'] is False
                assert not b.ok('event.subscriptions')
                assert not b.execute('event.poll', subscriptionId=old)['ok']
                peer = subscribe(b, taskId=tid)
                assert peer != old
                current = page(b,peer)
                assert [e['task']['taskId'] for e in current['events']] == [tid]
                assert page(a,old)['nextCursor'] == replay
                remove(b,peer)
            finally:
                b.close()
            assert page(a,old)['nextCursor'] == replay
        with attached(exe,profile) as c:
            assert not c.ok('event.subscriptions')
            assert not c.execute('event.poll',subscriptionId=old)['ok']
            fresh = subscribe(c)
            assert fresh != old
            p = page(c,fresh)
            assert c.ok('neo.task.list')['tasks'][0]['taskId'] == tid
            report['reconnect_initial'] = p['nextCursor']
            if p['events']: assert p['events'][0]['task']['taskId'] == tid
            next_id = task(c)
            assert page(c,fresh,p['nextCursor'])['events'][-1]['task']['taskId'] == next_id
            remove(c,fresh)
            report['classic_reconnect'] = 'old invalid; fresh delta'
    finally:
        host.terminate()
        host.wait(timeout=10)


def main(version):
    assert __debug__
    install = {'new':ROOT, 'old':ROOT/'../../luna11-base/PrismLauncher'}[version]/'install-release'
    with tempfile.TemporaryDirectory(prefix='luna-t03-') as tmp:
        runtime = Path(tmp)/'runtime'
        shutil.copytree(install,runtime)
        exe = runtime/'lunalauncher-cli.exe'
        report = {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in
                  (exe,exe.with_name('lunalauncher.exe'),Path(__file__))}
        for name in ('stdio','classic'):
            profile = Path(tmp)/name
            profile.mkdir()
            for app in ('PrismLauncher','PolyMC','multimc'):
                (profile/f'{app}_nomigrate.txt').touch()
            if name == 'stdio':
                s = Sidecar(exe,profile)
                try:
                    exercise(s,report)
                    active(s,Path(tmp),report)
                finally: s.close()
            else: classic(exe,profile,report)
    report['initial_replay_ok'] = report['initial'] == report['filtered_initial'] == report['reconnect_initial'] == 1
    print(report)
    (HERE/f't03-{version}.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')


    return 0 if report['initial_replay_ok'] else 1


if __name__ == '__main__': sys.exit(main(sys.argv[1]))
