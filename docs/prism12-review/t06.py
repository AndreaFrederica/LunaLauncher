"""Windows T06 isolated stream regression. Run with python -B t06.py old|new."""
import base64
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from api_sidecar_smoke import Sidecar


def guard():
    check = r'''$ErrorActionPreference='Stop'
    Get-CimInstance Win32_Process | Where-Object {
      $_.Name -match '^(pixi|meson|pythonw?|ninja|robocopy|xcopy|cmake|node)\.exe$' -and
      ($_.CommandLine -match '\s(install|deploy)(\s|$)|\bbuild-meson-release\b|\binstall-release\b' -and
       $_.CommandLine -notmatch 'runtime-matrix\.py|\s(test|test-install)\s|--no-rebuild')
    } | ForEach-Object { "$($_.Name):$($_.ProcessId)" }'''
    busy = subprocess.check_output(['powershell.exe','-NoProfile','-Command',check],
                                   creationflags=subprocess.CREATE_NO_WINDOW).strip()
    if busy:
        raise SystemExit(f'Install/build active; retry later: {busy!r}')


def manifest(path):
    result = {}
    for f in path.rglob('*'):
        if f.is_file():
            with f.open('rb') as src:
                result[f.relative_to(path).as_posix()] = hashlib.file_digest(src,'sha256').hexdigest()
    return result


class Stream:
    def __init__(self, s, op, **kw):
        self.s = s
        self.args = op + '.subscribe', kw
        self.info = s.ok(self.args[0], **kw)
        self.sid = self.info['subscriptionId']
        self.events = []

    def read(self):
        p = self.s.ok('event.poll', subscriptionId=self.sid, after=len(self.events))
        assert p['subscriptionId'] == self.sid and not p['dropped']
        for e in p['events']:
            assert e['subscriptionId'] == self.sid and e['sequence'] == len(self.events)+1
            assert e['instance'] == self.info['instance']
            self.events.append(e)
        assert p['nextCursor'] == len(self.events)
        return self.events

    def until(self, predicate, timeout=8):
        deadline = time.monotonic()+timeout
        while not predicate(self.read()):
            assert time.monotonic() < deadline, (self.args, [e['kind'] for e in self.events])
            time.sleep(.05)
        return self.events

    def compare_push(self):
        got = []
        while len(got) < len(self.events):
            batch = self.s.receive(lambda m: m.get('method') == 'launcher/stream' and
                                   m['params']['subscriptionId'] == self.sid, 5)['params']
            assert not batch['dropped'] and batch['events']
            got.extend(batch['events'])
            assert batch['nextCursor'] == len(got)
        assert got[:len(self.events)] == self.events

    def close(self):
        assert self.s.ok('event.unsubscribe', subscriptionId=self.sid)['removed']
        assert not self.s.ok('event.unsubscribe', subscriptionId=self.sid)['removed']
        assert not self.s.execute('event.poll', subscriptionId=self.sid)['ok']


def data(events, kind):
    return b''.join(base64.b64decode(e['data'],validate=True) for e in events if e['kind']==kind)


def console(s, root, report):
    stores = s.ok('instance-store.list')['stores']
    store, = [x['id'] for x in stores if Path(x['path']).resolve()==root/'instances']
    script = root/'pty.py'
    script.write_text('import sys\nprint("T06_READY",flush=True)\nfor line in sys.stdin:\n print("T06_REPLY:"+line.strip(),flush=True)\n')
    ref = s.ok('instance.create',type='server',name='T06 server',targetStoreId=store,
               executable=sys.executable,arguments=['-u',str(script)])['id']
    stream = Stream(s,'instance.console',instance=ref)
    first = stream.read()[0]
    assert first['kind']=='console.reset' and not first['available']
    for n in range(2):
        start = len(stream.events)
        try:
            assert s.ok('server.start',instance=ref)['running']
            stream.until(lambda es: b'T06_READY' in data(es[start:],'console.data'),15)
            s.ok('server.console.write',instance=ref,text=f'cycle{n}\r\n')
            stream.until(lambda es: f'T06_REPLY:cycle{n}'.encode() in data(es[start:],'console.data'))
            assert any(e['kind']=='console.reset' and e['available'] for e in stream.events[start:])
            assert any(e['kind']=='instance.state' and e['running'] for e in stream.events[start:])
        finally:
            s.ok('instance.kill',instance=ref)
        stream.until(lambda es: any(e['kind']=='instance.state' and not e['running'] for e in es[start:]))
        output = data(stream.events[start:],'console.data')
        assert output.count(b'T06_READY') == output.count(b'T06_REPLY:') == 1
    report['console'] = {'starts':2,'distinct_replies':2,'state':[e['running'] for e in stream.events if e['kind']=='instance.state'],
                         'reset':[e['available'] for e in stream.events if e['kind']=='console.reset']}
    return stream, ref


def logs(s, log, report):
    payload = ('T06 日志🙂\n'*6000).encode()
    log.write_bytes(b'skip'+payload)
    assert not s.execute('instance.log.subscribe',instance='client',file=str(log.parents[2]/'instance.cfg'))['ok']
    stream = Stream(s,'instance.log',instance='client',file=str(log),tailBytes=len(payload))
    assert stream.info['offset']==4
    stream.until(lambda es: len(data(es,'log.data')) >= len(payload))
    assert data(stream.events,'log.data') == payload
    pos = 4
    sizes = []
    for e in stream.events:
        assert e['offset']==pos and e['encoding']=='base64'
        sizes.append(len(data([e],'log.data')))
        assert 0 < sizes[-1] <= 32768
        pos += sizes[-1]
    def verify(blob, reset, offset):
        start = len(stream.events)
        events = stream.until(lambda es: any(e['kind']=='log.data' for e in es[start:]))[start:]
        assert [e['kind'] for e in events] == ['log.reset']*reset + ['log.data'], events
        assert events[-1]['offset']==offset and data(events,'log.data')==blob
    with log.open('ab') as f: f.write(b'append')
    verify(b'append',False,pos)
    log.write_bytes(b'short')
    verify(b'short',True,0)
    replacement = log.with_suffix('.new')
    replacement.write_bytes(b'longer replacement')
    assert getattr(replacement.stat(),'st_birthtime_ns',replacement.stat().st_ctime_ns) != getattr(log.stat(),'st_birthtime_ns',log.stat().st_ctime_ns)
    replacement.replace(log)
    verify(b'longer replacement',True,0)
    log.rename(log.with_suffix('.old'))
    stream.until(lambda es: es[-1]['kind']=='log.unavailable')
    time.sleep(.35)
    assert sum(e['kind']=='log.unavailable' for e in stream.read())==1
    log.write_bytes(b'restored log')
    verify(b'restored log',True,0)
    report['log'] = {'tail_chunks':sizes,'append_offset':pos,'resets':['truncate','longer_replace','restore'],
                     'unavailable':1,'outside_denied':True}
    return stream


def run(s,root,game,report):
    con, ref = console(s,root,report)
    log = game/'logs'/'t06.log'
    file = logs(s,log,report)
    mem = Stream(s,'runtime.memory')
    assert mem.read()
    assert not s.execute('multiplayer.log.subscribe',backend='terracotta')['ok']
    mp = Stream(s,'multiplayer.log',backend='yukari-connect')
    reset = mp.read()[0]
    assert reset['kind']=='multiplayer.log.reset' and reset['backend']=='yukari'
    assert reset['text']==s.ok('multiplayer.log',backend='yukari')['log']
    report['multiplayer'] = {'reset_chars':len(reset['text']),'matches_buffer':True,'terracotta_denied':True}
    res = Stream(s,'instance.resources',instance='client')
    mod = game/'mods'/'t06.jar'
    for mutate in (lambda:mod.write_bytes(b'fixture'),mod.unlink):
        before = len(res.read())
        mutate()
        res.until(lambda es: len(es)>before)
        time.sleep(.2)
    assert all(e['kind']=='resource.changed' for e in res.read())
    report['resource_events'] = len(res.events)
    # Probe a resource directory created after the watcher was registered.
    packs = game/'resourcepacks'
    before = len(res.read())
    packs.mkdir()
    res.until(lambda es: len(es)>before)
    time.sleep(.4)
    before = len(res.read())
    (packs/'new.zip').write_bytes(b'fixture')
    time.sleep(1.2)
    report['new_directory_child_events_1200ms'] = len(res.read())-before
    control = Stream(s,'instance.resources',instance='client')
    before = len(res.read())
    (packs/'control.zip').write_bytes(b'control')
    control.until(lambda es: len(es)>0)
    time.sleep(.4)
    report['second_child_by_subscription'] = [len(res.read())-before,len(control.read())]
    control.compare_push()
    control.close()
    for e in mem.until(lambda es: len(es)>=2):
        assert e['kind']=='memory.sample' and 0<=e['availableMiB']<=e['totalMiB'] and e['totalMiB']>0
        assert e['usedMiB']==e['totalMiB']-e['availableMiB']
        assert abs(e['usedPercent']-100*e['usedMiB']/e['totalMiB'])<1e-6
    report['memory_samples'] = len(mem.events)
    streams = [con,file,mem,mp,res]
    ids = {st.sid for st in streams}
    assert {x['subscriptionId'] for x in s.ok('event.subscriptions')}==ids
    for st in streams:
        st.compare_push()
        st.close()
    assert not s.ok('event.subscriptions')
    # A response barrier separates buffered notifications from post-unsubscribe events.
    s.call('ping')
    s.backlog.clear()
    mod.write_bytes(b'new')
    with log.open('ab') as f: f.write(b'post-release')
    try:
        assert s.ok('server.start',instance=ref)['running']
        time.sleep(2.6)
    finally:
        s.ok('instance.kill',instance=ref)
    s.call('ping')
    assert not any(m.get('method')=='launcher/stream' and m['params']['subscriptionId'] in ids for m in s.backlog)
    again = [Stream(s,st.args[0].removesuffix('.subscribe'),**st.args[1]) for st in streams]
    again += [Stream(s,'runtime.memory') for _ in range(11)]
    assert len(s.ok('event.subscriptions'))==16 and not s.execute('runtime.memory.subscribe')['ok']
    for st in again:
        assert st.sid not in ids
        st.close()
    assert not s.ok('event.subscriptions')
    report['release'] = {'push_poll_match':5,'post_release_old_pushes':0,'reallocated':16,'denied_17':True,'remaining':0}


def main(version):
    if not __debug__: raise RuntimeError('Assertions required')
    install = {'new':ROOT,'old':ROOT/'../../luna11-base/PrismLauncher'}[version]/'install-release'
    with tempfile.TemporaryDirectory(prefix='luna-t06-') as tmp:
        runtime,root = Path(tmp)/'runtime',Path(tmp)/'profile'
        if version=='new': guard()
        shutil.copytree(install,runtime)
        files = manifest(runtime)
        assert files == manifest(install)
        if version=='new': guard()
        report = {'version':version,'t06.py':hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                  'cli':files['lunalauncher-cli.exe'],'files_matched':len(files),
                  'manifest_sha256':hashlib.sha256(json.dumps(files,sort_keys=True).encode()).hexdigest()}
        client = root/'instances'/'client'
        game = client/'.minecraft'
        (game/'mods').mkdir(parents=True)
        (game/'logs').mkdir()
        (client/'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=T06\n')
        (client/'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
        for app in ('PrismLauncher','PolyMC','multimc'): (root/f'{app}_nomigrate.txt').touch()
        with patch.dict(os.environ,{'PYTHONHOME':sys.base_prefix,'PYTHONDONTWRITEBYTECODE':'1','TEMP':tmp,'TMP':tmp}):
            s = Sidecar(runtime/'lunalauncher-cli.exe',root)
        try: run(s,root,game,report)
        finally: s.close()
    print(report)
    (HERE/f't06-{version}.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')


if __name__=='__main__': main(sys.argv[1])
