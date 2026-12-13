"""Windows offline command comparison: python -B docs/prism12-review/l03.py old|new."""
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
sys.path.insert(0,str(ROOT/'tests'))
from api_sidecar_smoke import Sidecar

PROBE = r'''
import json, os, subprocess, sys
from pathlib import Path
phase, code, *args = sys.argv[1:]
java = []
if phase == 'wrap':
    split = args.index('JAVA_BOUNDARY')
    java = args[split+1:]
    args = args[:split]
row = dict(phase=phase, code=int(code), args=args, cwd=os.getcwd(), game=os.getenv('INST_MC_DIR'))
if java:
    row.update(java=Path(java[0]).name, entry=java[-1])
with Path(__file__).with_name('trace.jsonl').open('a', encoding='utf8') as f:
    print(json.dumps(row), file=f)
if java and not int(code):
    sys.exit(subprocess.run(java,timeout=20).returncode)
sys.exit(int(code))
'''


def digest(p):
    with p.open('rb') as src: return hashlib.file_digest(src,'sha256').hexdigest()


def guard():
    script = r'''$ErrorActionPreference='Stop'
    Get-CimInstance Win32_Process | Where-Object {
      $_.Name -match '^(pixi|meson|pythonw?|ninja|windeployqt|robocopy|xcopy|cmake|node)\.exe$' -and
      $_.CommandLine -match '\s(install|deploy)(\s|$)|\bbuild-meson-release\b|\binstall-release\b' -and
      $_.CommandLine -notmatch 'runtime-matrix\.py|\s(test|test-install)\s|--no-rebuild'
    } | ForEach-Object { "$($_.Name):$($_.ProcessId)" }'''
    busy = subprocess.check_output(['powershell.exe','-NoProfile','-Command',script],creationflags=subprocess.CREATE_NO_WINDOW).strip()
    if busy: raise SystemExit(f'Install active, retry later: {busy!r}')


def launch(runtime, root, java, case):
    data = root/'data'
    data.mkdir(parents=True)
    for app in ('PrismLauncher','PolyMC','multimc'): (data/f'{app}_nomigrate.txt').touch()
    version = root/'external store'/'.minecraft'/'versions'/'L03'
    version.mkdir(parents=True)
    shutil.copyfile(runtime/'jars/JavaCheck.jar',version/'L03.jar')
    (version/'L03.json').write_text(json.dumps(dict(id='L03',type='release',mainClass='JavaCheck',
        minecraftArguments='',libraries=[],javaVersion=dict(majorVersion=21))))
    (data/'instance-stores.json').write_text(json.dumps(dict(formatVersion=1,InstanceStores=[dict(
        id='external',name='external',path=str(version.parents[2]),format='vanilla-compatible',
        origin='user',enabled=True,writable=True)])))
    (data/'lunalauncher.cfg').write_text('[General]\nLanguage=en_US\nJavaPath='+java.as_posix()+
        '\nAutomaticJava=false\nAutoUpdate=false\nUseDiscreteGpu=false\nRecommendDiscreteGpu=false\n')
    probe = root/'command probe.py'
    probe.write_text(PROBE)
    with patch.dict(os.environ,dict(TMP=str(root),TEMP=str(root),PYTHONDONTWRITEBYTECODE='1')):
        s = Sidecar(runtime/'lunalauncher-cli.exe',data)
    try:
        iid, = [i['id'] for i in s.ok('instance.list') if i['name']=='L03']
        game = Path(s.ok('instance.info',instance=iid)['gameRoot'])
        assert game.resolve().is_relative_to(root) and ' ' in str(game)
        def command(phase, code=0):
            args = '"two words" "${INST_MC_DIR}"'
            if case=='expand': args = '"two words" $INST_MC_DIR ${INST_MC_DIR}'
            if case=='quotes': args = r'''"two words" 'single words' "C:\Demo Folder\file.jar"'''
            if phase!='wrap':
                if case=='apostrophe': args = "O'Brien next"
                if case=='trailing_slash': args = r'"C:\Demo Folder\" next'
                if case=='escaped_slash': args = r'"C:\Demo Folder\\" next'
            exe = sys.executable if case=='native_wrapper' and phase=='wrap' else Path(sys.executable).as_posix()
            return f'"{exe}" -B "{probe.as_posix()}" {phase} {code} {args}' + (' JAVA_BOUNDARY' if phase=='wrap' else '')
        pre = command('pre',11 if case=='pre_fail' else 0)
        append = command('append',12 if case=='append_fail' else 0)
        wrapper = command('wrap',13 if case=='wrapper_fail' else 0)
        post = command('post',14 if case=='post_fail' else 0)
        if case in ('shell_on','shell_off'):
            append = 'if 1==1 echo L03_NATIVE>l03-shell.txt'
        if case=='shell_fail': append = 'exit /b 17'
        if case=='disabled': append = 'exit /b 19'
        if case=='empty': pre = append = wrapper = post = ''
        if case=='empty_pre': pre = '""'
        if case=='empty_append': append = '""'
        if case=='empty_post': post = '""'
        if case=='empty_wrap': wrapper = '""'
        if case=='missing_pre': pre = 'L03-not-present-26623.exe'
        if case=='missing_wrapper': wrapper = 'L03-not-present-26623.exe'
        settings = dict(OverrideCommands=True, PreLaunchCommand=pre, WrapperCommand=wrapper, PostExitCommand=post,
            EnableAppendPreLaunchCommand=case!='disabled', AppendPreLaunchCommand=append,
            AppendPreLaunchCommandUseShell=case in ('shell_on','shell_fail','disabled'))
        if case.startswith('preload_'):
            s.ok('settings.set', scope='launcher', key='PreLoadCommand', value=command('global'))
            if case=='preload_inherit':
                settings = {'OverrideCommands':False}
            else:
                settings['PreLoadCommand'] = command('preload', 27 if case=='preload_fail' else 0)
        for k,v in settings.items(): s.ok('settings.set',scope='instance',instance=iid,key=k,value=v)
        sub = s.ok('instance.lifecycle.subscribe')['subscriptionId']
        result = s.execute('instance.launch',instance=iid,mode='offline',offlineName='L03Tester')
        deadline = time.monotonic()+35
        while True:
            events = s.ok('event.poll',subscriptionId=sub)['events']
            if events: break
            assert time.monotonic()<deadline, result
            time.sleep(.1)
        assert len(events)==1 and events[0]['kind']=='instance.finished'
        event = events[0]['data']
        assert event['instance']==iid and not event['aborted']
        trace = root/'trace.jsonl'
        rows = [json.loads(line) for line in trace.read_text().splitlines()] if trace.exists() else []
        for row in rows:
            row['cwd'] = Path(row['cwd']).resolve()==game.resolve()
            row['game'] = bool(row['game']) and Path(row['game']).resolve()==game.resolve()
            row['args'] = [a.replace(str(game),'<game>').replace(str(root),'<root>').replace(str(game).replace(chr(92),''),'<game-without-backslashes>') for a in row['args']]
        marker = game/'l03-shell.txt'
        out = dict(api_ok=result['ok'],success=event['succeeded'],started=event['gameStarted'],exit=event.get('exitCode'),
            reason=event['reason'].strip().replace(str(root),'<root>').replace(sys.executable.replace(chr(92),''),'<python-without-backslashes>'), shell_marker=marker.exists() and marker.read_text().strip()=='L03_NATIVE',
            java_check='java.vendor=' in event['console'],trace=rows)
        print(case,out['success'],out['reason'],[x['phase'] for x in rows],flush=True)
        return out
    finally: s.close()


CASES = 'direct native_wrapper shell_on shell_off disabled expand quotes empty pre_fail append_fail shell_fail wrapper_fail post_fail missing_pre missing_wrapper apostrophe trailing_slash escaped_slash'.split()


def main(version):
    if not __debug__: raise RuntimeError('Assertions required')
    java = Path(os.environ.get('L03_JAVA',r'C:\Program Files\Zulu\zulu-21\bin\java.exe'))
    assert java.is_file()
    install = {'old':ROOT/'../../luna11-base/PrismLauncher','new':ROOT}[version]/'install-release'
    with tempfile.TemporaryDirectory(prefix='luna-l03-') as temp:
        runtime = Path(temp)/'runtime'
        if version=='new': guard()
        shutil.copytree(install,runtime)
        def manifest(d): return {f.relative_to(d).as_posix():digest(f) for f in d.rglob('*') if f.is_file()}
        files = manifest(runtime)
        assert files==manifest(install)
        if version=='new': guard()
        report = dict(version=version,script=digest(Path(__file__)),cli=files['lunalauncher-cli.exe'],
            fixture=files['jars/JavaCheck.jar'],java=digest(java),matched=len(files),
            manifest=hashlib.sha256(json.dumps(files,sort_keys=True).encode()).hexdigest(),cases={})
        # The old launcher calls takeFirst on an empty list without a guard.
        extra = ['empty_pre','empty_append','empty_post','empty_wrap'] if version=='new' else []
        for case in CASES+extra:
            report['cases'][case]=launch(runtime,Path(temp)/case,java,case)
    (HERE/f'l03-{version}.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')


    for name,c in report['cases'].items():
        phases = [r['phase'] for r in c['trace']]
        expected = dict(empty=[], shell_on=['pre','wrap','post'], disabled=['pre','wrap','post'],
            shell_off=['pre'], shell_fail=['pre'], pre_fail=['pre'], append_fail=['pre','append'],
            wrapper_fail=['pre','append','wrap'], missing_pre=[], missing_wrapper=['pre','append'],
            empty_pre=[], empty_append=['pre'], empty_post=['pre','append','wrap'], empty_wrap=['pre','append'])
        old_native = version=='old' and name=='native_wrapper'
        if old_native: expected[name] = ['pre','append']
        assert phases==expected.get(name,['pre','append','wrap','post']), (name,c)
        assert c['shell_marker']==(name=='shell_on')
        assert c['started']==('wrap' in phases or name=='empty')
        assert c['java_check']==(c['started'] and name!='wrapper_fail')
        assert c['exit']==(13 if name=='wrapper_fail' else 0 if c['started'] else None)
        assert c['success']==(c['java_check'] and name not in ('post_fail','empty_post'))
        for r in c['trace']:
            assert r['cwd'] and r['game']
            if r['phase']=='wrap': assert r['java']=='java.exe' and r['entry']=='org.prismlauncher.EntryPoint'
            if version=='new' and name not in ('apostrophe','trailing_slash','escaped_slash'):
                assert r['args']==dict(expand=['two words','<game>','<game>'],
                    quotes=['two words','single words',r'C:\Demo Folder\file.jar']).get(name,['two words','<game>'])
        if name in ('pre_fail','append_fail','shell_fail','post_fail'):
            assert str(dict(pre_fail=11,append_fail=12,shell_fail=17,post_fail=14)[name]) in c['reason']
        if name.startswith('empty_'): assert 'empty' in c['reason']


if __name__=='__main__': main(sys.argv[1])
