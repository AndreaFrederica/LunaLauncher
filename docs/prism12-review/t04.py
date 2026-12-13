"""T04: real MCP task lifecycle tests on stable, disposable Windows installs. Run with -B."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import time
import zipfile
from contextlib import closing
from datetime import datetime

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from api_sidecar_smoke import Sidecar

INSTALLS = {'baseline': ROOT.parents[1] / 'luna11-base/PrismLauncher/install-release',
            'review': ROOT / 'install-release'}
COUNT = 3200


def sha(path):
    with path.open('rb') as data:
        return hashlib.file_digest(data, 'sha256').hexdigest()


def manifest(root):
    return {p.relative_to(root).as_posix(): sha(p) for p in sorted(root.rglob('*')) if p.is_file()}


def stable_copy(source, target):
    # Check all installed files, not just the EXE. Never execute a mixed copy.
    built = source.parent/'build-meson-release/launcher/lunalauncher-cli.exe'
    before = manifest(source)
    assert 'lunalauncher-cli.exe' in before
    if source==INSTALLS['review']:
        assert sha(built)==before['lunalauncher-cli.exe'], 'CLI install not current'
    time.sleep(6)
    assert manifest(source) == before, 'Install changing before copy; retry after install'
    shutil.copytree(source, target)
    assert manifest(source) == before == manifest(target), 'Install changed during copy'
    if source==INSTALLS['review']:
        assert sha(built)==before['lunalauncher-cli.exe'], 'Build CLI changed during copy'
    return dict(buildCliMatched=True if source==INSTALLS['review'] else None,files=len(before), cliSha256=before['lunalauncher-cli.exe'],
                manifestSha256=hashlib.sha256(json.dumps(before, sort_keys=True).encode()).hexdigest(),
                stableSeconds=6, sourceAndCopyMatch=True)


def launch(s, op, **params):
    result = s.call('launcher/execute', {'operation':'neo.task.start', 'parameters':{'operation':op,'parameters':params}})
    assert result['ok'], result.get('error')
    return result['data']


def status(s, t):
    return s.ok('neo.task.status', taskId=t['taskId'])


def wait(s, task, predicate=lambda t: t['finished']):
    until = time.monotonic() + 80
    while time.monotonic() < until:
        current = status(s, task)
        if predicate(current):
            return current
        assert not current['finished'], (current['state'],current['error'][:160])
        time.sleep(.025)
    raise AssertionError('task state timed out: ' + current['status'][:120])


def events(s, tasks):
    # Sidecar.response() leaves notifications in FIFO order. Ping acts as a read barrier.
    assert s.call('ping') == {}
    names = {task['taskId']:label for label,task in tasks.items()}
    result, last = [], {}
    for msg in s.backlog:
        p = msg.get('params', {})
        if msg.get('method') != 'launcher/event' or p.get('kind') != 'task':
            continue
        t = p['task']
        label = names.get(t['taskId'])
        if not label:
            continue
        state = t['state']
        if t['finished'] or last.get(label) != state:
            result.append(label+':'+state)
        last[label] = state
    return result


def assert_sequence(trace, label, expected):
    states = [entry.split(':')[1] for entry in trace if entry.startswith(label+':')]
    assert states == expected, (trace,label,expected)


def make_zip(path, count):
    prefix = '.minecraft/versions/Custom/'
    metadata = dict(id='Custom',minecraftVersion='1.20.1',mainClass='example.Main',
                    javaVersion={'majorVersion':17},libraries=[])
    with zipfile.ZipFile(path,'w',zipfile.ZIP_STORED) as pack:
        pack.writestr(prefix+'Custom.json', json.dumps(metadata))
        pack.writestr(prefix+'Custom.jar', b't04-client')
        for i in range(count):
            pack.writestr(prefix+f'config/t04-{i}.cfg', b'fixture=true\n'*16)


def cleanup_barriers(s, active, successor, staged, destination):
    # Preserve Sidecar's FIFO; inspect the original staging paths at the first
    # observation of each transition, not after the smaller import completes.
    pending = [(active['taskId'],'cancelled'), (successor['taskId'],'running')]
    checks = []
    index = 0
    limit = time.monotonic()+45
    while pending:
        if index == len(s.backlog):
            s.backlog.append(s.messages.get(timeout=max(.01,limit-time.monotonic())))
        msg = s.backlog[index]
        index += 1
        assert 'invalid_stdout' not in msg
        params = msg.get('params',{})
        if params.get('kind') != 'task':
            continue
        task = params['task']
        pair = (task['taskId'],task['state'])
        if pair not in pending:
            continue
        assert pair == pending.pop(0), 'lock successor ran before cancellation terminal'
        assert not destination.exists() and not any(path.exists() for path in staged), 'staging still visible'
        checks.append(task['state'])
    return checks


def import_cancel(s, root, fmt, large, small):
    store = root / fmt
    s.ok('instance-store.add',id=fmt,name=fmt,path=str(store),format=fmt,enabled=True,writable=True)
    base = store if fmt=='prism' else store/'.minecraft/versions'
    def submit(name, source):
        return launch(s,'instance.import',source=str(source),name=name,targetStoreId=fmt,targetFormat=fmt)
    def staging():
        return list((store/'.tmp').glob('*')) + list(base.glob('Cancelled.tmp-*'))
    active = submit('Cancelled',large)
    assert {'instances','interactive-install'} <= set(active['writes'])
    copy = wait(s,active,lambda t:'复制实例文件' in t['status'] and 0 < t['progress'] < t['total'])
    queued = submit('NeverStarted',small)
    next_task = submit('Next',small)
    assert queued['state'] == next_task['state'] == 'queued'
    assert queued['startedAt']==next_task['startedAt']==0
    for _ in range(2):
        removed = s.ok('neo.task.cancel',taskId=queued['taskId'])
        assert removed['state']=='cancelled' and removed['finished'] and not removed['startedAt']
    assert status(s,next_task)['state']=='queued'
    staged = staging()
    files = sum(1 for d in staged for _ in d.rglob('t04-*.cfg'))
    assert files > 0, (fmt,files,[x.name for x in store.iterdir()])
    start = time.monotonic()
    ack = s.ok('neo.task.cancel',taskId=active['taskId'])
    ms = round(1000*(time.monotonic()-start),2)
    assert ms < 2000 and ack['cancelRequested']
    observed = status(s,next_task)
    checks = cleanup_barriers(s,active,next_task,staged,base/'Cancelled')
    terminal = wait(s,active)
    assert terminal['state']=='cancelled' and terminal['finishedAt']
    assert not (base/'Cancelled').exists() and not (base/'NeverStarted').exists()
    assert not any(p.exists() for p in staged) and not list(base.glob('Cancelled.tmp-*'))
    successor = wait(s,next_task)
    assert successor['state']=='succeeded', successor['error'][:160]
    assert successor['startedAt'] >= terminal['finishedAt']
    assert not staging() and not list(base.glob('*.tmp-*'))
    assert list((base/'Next').rglob('t04-0.cfg'))
    trace = events(s,dict(active=active,queued=queued,next=next_task))
    assert_sequence(trace,'active',['queued','running','cancelled'])
    assert_sequence(trace,'queued',['queued','cancelled'])
    assert_sequence(trace,'next',['queued','running','succeeded'])
    assert trace.index('active:cancelled') < trace.index('next:running')
    return dict(writes=sorted(active['writes']),copyProgress=[copy['progress'],copy['total']],stagedFiles=files,
                ackMs=ms,ackState=ack['state'],followerAfterAck=observed['state'],
                successorLagMs=successor['startedAt']-terminal['finishedAt'],activeStagingGone=True,
                cleanAtEvents=checks,followerMarker=True,trace=trace)


def synchronous(s):
    # Both are local: one immediately returns the recognizer list, one rejects a missing instance.
    cases=[]
    for op,params,expected in [('external-launchers.list-recognizers',{},'succeeded'),
                               ('instance.export',dict(instance='t04-absent'),'failed')]:
        for i in range(3):
            t = launch(s,op,**params)
            done = wait(s,t)
            assert done['state']==expected and done['finishedAt']>=done['startedAt']>0
            after = s.ok('neo.task.cancel',taskId=t['taskId'])
            assert after['state']==expected and after['finishedAt']==done['finishedAt'] and not after['cancelRequested']
            trace = events(s,{'sync':t})
            assert_sequence(trace,'sync',['queued','running',expected])
            cases.append(dict(operation=op,trace=trace,durationMs=done['finishedAt']-done['startedAt']))
    return cases


def sync_queue(s):
    # One stdin write queues all handlers before the deferred startRecord().
    # All recognizer snapshots use the same global lock and finish inline.
    ids = [f'burst-{i}' for i in range(8)]
    params = dict(operation='neo.task.start',parameters=dict(operation='external-launchers.list-recognizers',parameters={}))
    s.write(b''.join((json.dumps(dict(jsonrpc='2.0',id=i,method='launcher/execute',params=params))+'\n').encode() for i in ids))
    tasks = {i:s.response(i)['result']['data'] for i in ids}
    assert len({t['taskId'] for t in tasks.values()})==len(ids)
    assert all(t['writes']==['global'] for t in tasks.values())
    initially_queued = sum(t['state']=='queued' for t in tasks.values())
    assert initially_queued>0
    for t in tasks.values():
        assert wait(s,t)['state']=='succeeded'
    trace=events(s,tasks)
    for label in tasks:
        assert_sequence(trace,label,['queued','running','succeeded'])
    running=None
    for item in trace:
        label,state=item.split(':')
        if state=='running':
            assert running is None
            running=label
        elif state=='succeeded':
            assert running==label
            running=None
    assert running is None
    return dict(initiallyQueued=initially_queued,trace=trace)


def migration(s,root,profile):
    source = root/'old-prism'
    assets = source/'assets'/'t04'
    assets.mkdir(parents=True)
    (source/'prismlauncher.cfg').write_bytes(b'[General]\nConfigVersion=1.3\nLanguage=en_US\n')
    for i in range(COUNT):
        (assets/f'{i:05}.dat').write_bytes(f'asset-{i}'.encode())
    dest = profile/'assets'/'t04'
    dest.mkdir(parents=True,exist_ok=True)
    (assets/'keep').write_bytes(b'old')
    (dest/'keep').write_bytes(b'current')
    before = manifest(assets)
    active = launch(s,'startup.migrate',source=str(source))
    assert {'instances','accounts','java','launcher-configuration'} <= set(active['writes'])
    end = time.monotonic()+25
    while not next(dest.glob('*.dat'),None):
        assert time.monotonic()<end and not status(s,active)['finished']
        time.sleep(.015)
    next_task = launch(s,'account.login',type='yggdrasil',username='NoPassword')
    assert next_task['state']=='queued' and not next_task['startedAt']
    copied = len(list(dest.glob('*.dat')))
    assert 0 < copied < COUNT
    denied = s.execute('neo.task.cancel',taskId=active['taskId'])
    assert not denied['ok'] and 'Migration must finish copying' in denied['error'],denied
    current = status(s,active)
    assert current['state']=='running' and not current['cancelRequested']
    assert status(s,next_task)['state']=='queued'
    final = wait(s,active)
    assert final['state']=='succeeded' and not final['cancelRequested']
    follow = wait(s,next_task)
    assert follow['state']=='failed' and 'password' in follow['error'].lower()
    assert follow['startedAt']>=final['finishedAt']
    assert before == manifest(assets)
    assert manifest(dest)=={**before,'keep':hashlib.sha256(b'current').hexdigest()}
    trace = events(s,dict(migrate=active,next=next_task))
    assert_sequence(trace,'migrate',['queued','running','succeeded'])
    assert_sequence(trace,'next',['queued','running','failed'])
    assert trace.index('migrate:succeeded')<trace.index('next:running')
    return dict(writes=sorted(active['writes']),filesWhenCancelled=copied,rejection=denied['error'],
                unchangedSource=True,matchingAssets=COUNT,existingPreserved=True,trace=trace)


def run(label):
    with tempfile.TemporaryDirectory(prefix='t04-') as tmp:
        root=Path(tmp)
        runtime=root/'runtime'
        report=dict(label=label,install=stable_copy(INSTALLS[label],runtime))
        print('stable copy',label,report['install'],flush=True)
        scratch=root/'temp'
        scratch.mkdir()
        os.environ.update(TEMP=str(scratch),TMP=str(scratch))
        large,small=root/'large.zip',root/'small.zip'
        make_zip(large,COUNT)
        make_zip(small,1)
        original=[sha(large),sha(small)]
        exe=runtime/'lunalauncher-cli.exe'
        with closing(Sidecar(exe,root/'imports')) as s:
            report['synchronous']=synchronous(s)
            report['syncQueue']=sync_queue(s)
            print('sync burst:',report['syncQueue']['initiallyQueued'],'queued',flush=True)
            for fmt in ['prism','vanilla-compatible']:
                report[fmt]=import_cancel(s,root,fmt,large,small)
                print(fmt,report[fmt],flush=True)
            assert all(t['finished'] for t in s.ok('neo.task.list')['tasks'])
        assert [sha(large),sha(small)]==original
        report['zipSha256Unchanged']=original
        with closing(Sidecar(exe,root/'migration')) as s:
            report['migration']=migration(s,root,root/'migration')
        report['scriptSha256']=sha(Path(__file__))
        report['completed']=datetime.now().astimezone().isoformat(timespec='seconds')
        return report


if __name__=='__main__':
    if not __debug__: raise RuntimeError('Assertions required')
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('label',choices=INSTALLS)
    label=parser.parse_args().label
    report=run(label)
    (HERE/f't04-{label}.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf8')
    print('PASS',label,report['migration'])
