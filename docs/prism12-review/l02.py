"""Offline Windows L02. Run python -B docs/prism12-review/l02.py old|new. No compilation."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from datetime import datetime
from unittest.mock import patch
from uuid import UUID
import psutil

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0,str(ROOT/'tests'))
from api_sidecar_smoke import Sidecar


def digest(p):
    with p.open('rb') as f: return hashlib.file_digest(f,'sha256').hexdigest()


def manifest(path):
    return {p.relative_to(path).as_posix():digest(p) for p in path.rglob('*') if p.is_file()}


def guard(exe):
    cmd = r'''$ErrorActionPreference='Stop'
    $busy = Get-CimInstance Win32_Process | Where-Object {
      $_.Name -match '^(pixi|meson|pythonw?|ninja|windeployqt|robocopy|xcopy|cmake|node)\.exe$' -and
      $_.CommandLine -match '\s(install|deploy)(\s|$)|\bbuild-meson-release\b|\binstall-release\b' -and
      $_.CommandLine -notmatch 'runtime-matrix\.py|\s(test|test-install)\s|--no-rebuild|pixi_sfx_compact.py'
    }
    if ($busy) { throw 'Install active, retry later' }
    (Get-Item -LiteralPath $env:L02_EXE).VersionInfo.ProductVersion'''
    return subprocess.check_output(['powershell.exe','-NoProfile','-Command',cmd],
        env={**os.environ,'L02_EXE':str(exe)},creationflags=subprocess.CREATE_NO_WINDOW).decode().strip()


def fixture(tmp,runtime,jdk):
    java = tmp/'jdk'/'bin/java.exe'
    for d in ('bin','conf','lib'):
        shutil.copytree(jdk/d,tmp/'jdk'/d)
    shutil.copyfile(jdk/'release',tmp/'jdk/release')
    assert digest(java)==digest(jdk/'bin/java.exe')
    data = tmp/'data'
    data.mkdir()
    for name in ('PrismLauncher','PolyMC','multimc'): (data/f'{name}_nomigrate.txt').touch()
    store = tmp/'offline'
    for name,main,jar in [('L02A','JavaCheck',runtime/'jars/JavaCheck.jar'),
                          ('L02B','TableExample',jdk/'demo/jfc/TableExample/TableExample.jar')]:
        folder = store/'.minecraft/versions'/name
        folder.mkdir(parents=True)
        shutil.copyfile(jar,folder/f'{name}.jar')
        (folder/f'{name}.json').write_text(json.dumps(dict(id=name,type='release',mainClass=main,
            minecraftArguments='',libraries=[],javaVersion=dict(majorVersion=21))))
    (data/'instance-stores.json').write_text(json.dumps(dict(formatVersion=1,InstanceStores=[dict(
        id='external',name='external',path=str(store),format='vanilla-compatible',origin='user',enabled=True,writable=True)])))
    (data/'lunalauncher.cfg').write_text('[General]\nLanguage=en_US\nJavaPath='+java.as_posix()+
        '\nAutomaticJava=false\nAutoUpdate=false\nUseDiscreteGpu=false\nRecommendDiscreteGpu=false\n'
        'JvmArgs=-Djava.awt.headless=true -Xint -Xshare:off -Xlog:class+load=info:file=l02-classes.log\n')
    probe = tmp/'mark.py'
    probe.write_text('from pathlib import Path\nmarker,code=Path("step.txt").read_text().split()\n'
                     'print(marker,flush=True)\nraise SystemExit(int(code))\n')
    return data,java,probe


MODES = ['failure','normal','stop','crash']
MARK = {mode:'L02_TOKEN_'+mode.upper()+'_QZ' for mode in MODES}


def exercise(s,java,probe,report):
    instances = {i['name']:i['id'] for i in s.ok('instance.list')}
    assert instances['L02A']!=instances['L02B']
    games = {}
    for name in ('L02A','L02B'):
        iid = instances[name]
        game = Path(s.ok('instance.info',instance=iid)['gameRoot'])
        assert game.resolve().is_relative_to(probe.parent)
        games[name] = game
        for k,v in dict(OverrideCommands=True,PreLaunchCommand=f'"{Path(sys.executable).as_posix()}" -B "{probe.as_posix()}"').items():
            s.ok('settings.set',scope='instance',instance=iid,key=k,value=v)
    assert games['L02A']!=games['L02B']
    def subscribe(): return s.ok('instance.lifecycle.subscribe')['subscriptionId']
    def read(sid,after=0):
        p = s.ok('event.poll',subscriptionId=sid,after=after)
        assert not p['dropped'] and not p['hasMore'] and p['nextCursor']==after+len(p['events'])
        for i,e in enumerate(p['events'],after+1):
            assert e['kind']=='instance.finished' and e['subscriptionId']==sid and e['sequence']==i
        return p['events']
    def fresh():
        sid=subscribe()
        time.sleep(.25)
        assert not read(sid)
        return sid
    primary=fresh()
    ids=[]
    for index,mode in enumerate(MODES):
        name='L02A' if index<2 else 'L02B'
        iid=instances[name]
        game=games[name]
        (game/'step.txt').write_text(MARK[mode]+(' 23' if mode=='failure' else ' 0'))
        result=s.execute('instance.launch',instance=iid,mode='offline',offlineName='L02Tester')
        deadline=time.monotonic()+30
        if mode=='stop':
            assert result['ok'],result
            log=game/'l02-classes.log'
            while not (log.is_file() and b'] TableExample source:' in log.read_bytes()):
                assert time.monotonic()<deadline and not read(primary,index), ('did not observe live Java fixture',log.exists())
                time.sleep(.005)
            child,=[p for p in psutil.Process(s.process.pid).children() if Path(p.exe()).samefile(java)]
            assert Path(child.cwd()).samefile(game) and child.is_running()
            s.ok('instance.kill',instance=iid)
            report['kill_after_main_class_loaded']=True
        while not (events:=read(primary,index)):
            assert time.monotonic()<deadline,(mode,result)
            time.sleep(.05)
        assert len(events)==1
        e=events[0]['data']
        assert UUID(e['launchId']) not in ids
        ids.append(UUID(e['launchId']))
        assert e['instance']==iid and e['name']==name
        assert datetime.fromisoformat(e['startedAt'])<=datetime.fromisoformat(e['finishedAt'])
        console=e['console']
        row={k:e[k] for k in ('launchId','name','gameStarted','succeeded','aborted','reason','consoleTruncated')}
        row.update(launch_ok=result['ok'],exitCode=e.get('exitCode'),exitCodePresent='exitCode' in e,
                   markers=[m for m,token in MARK.items() if token in console],
                   java_check='java.vendor=' in console,headless_exception='java.awt.HeadlessException' in console,
                   table_stack='TableExample.main' in console,console_chars=len(console))
        print(mode,row,flush=True)
        report['cases'][mode]=row
        assert row['markers']==[mode] and not row['consoleTruncated']
        assert row['gameStarted']==(mode!='failure') and row['succeeded']==(mode=='normal') and row['aborted']==(mode=='stop')
        assert row['java_check']==(mode=='normal') and row['headless_exception']==(mode=='crash')
        if mode=='failure':
            assert not result['ok'] and '23' in e['reason'] and 'exitCode' not in e
            late=fresh()
        if mode!='failure': assert result['ok']
        if mode=='normal': assert e['exitCode']==0 and not e['reason']
        if mode=='stop':
            assert not child.is_running() and e['exitCode'] not in (0,2)
            assert e['reason']==('Aborted' if report['version']=='12.0.0.0' else 'Game crashed.')
        if mode=='crash': assert e['exitCode']==2 and row['table_stack'] and e['reason']=='Game crashed.'
    final=fresh()
    time.sleep(1)
    for sid,expected in [(primary,ids),(late,ids[1:]),(final,[])]:
        history=read(sid)
        assert [UUID(e['data']['launchId']) for e in history]==expected
        assert not read(sid,len(expected))
        s.call('ping')
        pushed=[e for m in s.backlog if m.get('method')=='launcher/stream' and m['params']['subscriptionId']==sid for e in m['params']['events']]
        assert pushed==history
        assert s.ok('event.unsubscribe',subscriptionId=sid)['removed']
    report['poll_and_push']={'original':4,'after_failure':3,'after_crash':0,'duplicate_ids':0,'empty_at_end_cursor':True}


def main(version):
    if not __debug__: raise RuntimeError('Assertions required')
    jdk=Path(os.environ.get('L02_JDK',r'C:\Program Files\Zulu\zulu-21'))
    install=({'old':ROOT/'../../luna11-base/PrismLauncher','new':ROOT}[version]/'install-release').resolve()
    with tempfile.TemporaryDirectory(prefix='luna-l02-') as folder:
        tmp=Path(folder)
        runtime=tmp/'runtime'
        v=guard(install/'lunalauncher-cli.exe')
        assert v=={'old':'11.0.2.0','new':'12.0.0.0'}[version],v
        shutil.copytree(install,runtime)
        files=manifest(runtime)
        assert files==manifest(install)
        exe=runtime/'lunalauncher-cli.exe'
        assert guard(exe)==v
        data,java,probe=fixture(tmp,runtime,jdk)
        report=dict(version=v,cli=digest(exe),matched=len(files),script=digest(Path(__file__)),
            manifest=hashlib.sha256(json.dumps(files,sort_keys=True).encode()).hexdigest(),java=digest(java),
            java_version=next(x for x in (tmp/'jdk/release').read_text().splitlines() if x.startswith('JAVA_VERSION=')),
            java_check=files['jars/JavaCheck.jar'],table=digest(jdk/'demo/jfc/TableExample/TableExample.jar'),cases={})
        with patch.dict(os.environ,dict(TEMP=folder,TMP=folder,JAVA_HOME=str(tmp/'jdk'),PYTHONDONTWRITEBYTECODE='1',
                                        JAVA_TOOL_OPTIONS='-Djava.awt.headless=true',_JAVA_OPTIONS='',JDK_JAVA_OPTIONS='')):
            s=Sidecar(exe,data)
        try: exercise(s,java,probe,report)
        finally: s.close()
    (HERE/f'l02-{version}.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')


if __name__=='__main__': main(sys.argv[1])
