"""L04 Windows offline regression. Run python -B docs/prism12-review/l04.py new|old."""
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile
import time
from contextlib import closing
from pathlib import Path
from unittest.mock import patch
from zipfile import ZipFile

from l02 import HERE, ROOT, Sidecar, digest, guard, manifest

# Never pass a deliberately excessive heap request through to a JVM.
PROBE = '''import json, subprocess, sys
from pathlib import Path
args = sys.argv[1:]
heap = [a for a in args if a.startswith(('-Xms','-Xmx'))]
Path(__file__).with_suffix('.json').write_text(json.dumps([args[0],heap]))
if not Path(__file__).parent.name.startswith('ram_') and sorted(heap) == ['-Xms64m','-Xmx256m']:
    raise SystemExit(subprocess.call(args,stdin=sys.stdin,stdout=sys.stdout,stderr=sys.stderr))
print('L04_HEAP_INTERCEPTED', flush=True)
'''


def put(path, obj):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj, indent=2) + '\n', encoding='utf8')


def seed(root, runtime, java, case):
    data = root/'data'
    inst = data/'instances/L04'
    libs = inst/'libraries'
    libs.mkdir(parents=True)
    for app in ('PrismLauncher', 'PolyMC', 'multimc'):
        (data/f'{app}_nomigrate.txt').touch()
    (data/'lunalauncher.cfg').write_text('[General]\nLanguage=en_US\nAutoUpdate=false\nAutomaticJavaDownload=false\n'
        'RecommendDiscreteGpu=false\nUseDiscreteGpu=false\nJavaPath='+java.as_posix()+'\n', encoding='utf8')
    (inst/'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=L04\n')
    component = dict(uid='net.minecraft', version='1.21.1')
    put(inst/'mmc-pack.json', dict(formatVersion=1, components=[component]))
    def local(name):
        return {'name':f'l04:{name}:1', 'MMC-hint':'local', 'MMC-filename':name+'.jar'}
    put(inst/'patches/net.minecraft.json', dict(**component, formatVersion=1, name='Minecraft',
        mainClass='JavaCheck', minecraftArguments='', compatibleJavaMajors=[21], javaVersion=dict(majorVersion=21),
        libraries=[local('support')], mainJar=local('client')))
    client = libs/'client.jar'
    shutil.copyfile(runtime/'jars/JavaCheck.jar', client)
    put(inst/'luna-imported/client-artifact.json', dict(path='libraries/client.jar', sha256=digest(client), bytes=client.stat().st_size))
    if case == 'client_changed':
        content = bytearray(client.read_bytes())
        content[-1] ^= 1
        client.write_bytes(content)
    if case != 'library_missing':
        with ZipFile(libs/'support.jar','w') as jar:
            jar.writestr('l04.txt', 'offline fixture')
    (root/'probe.py').write_text(PROBE)
    return data


def launch(s, iid, answer):
    sub = s.ok('instance.lifecycle.subscribe')['subscriptionId']
    req = s.start('instance.launch', instance=iid, mode='offline', offlineName='L04Tester')
    prompts = []
    while True:
        m = s.receive(lambda msg: msg.get('id') == req or msg.get('params',{}).get('kind') == 'input', timeout=90)
        if m.get('id') == req:
            result = m['result']
            break
        p = m['params']
        assert not prompts and answer is not None and p['choices'] == ['Cancel','Continue'], p
        assert p['requestId'] == req and re.fullmatch(r'Not enough RAM: required 131072 MiB, available \d+ MiB. Continue anyway\?',p['prompt']), p
        prompts.append(p['prompt'])
        assert s.call('launcher/respond',dict(interactionId=p['interactionId'], value=answer))['accepted']
    deadline = time.monotonic()+30
    while True:
        poll = s.ok('event.poll',subscriptionId=sub)
        if poll['events']:
            break
        assert time.monotonic() < deadline, result
        time.sleep(.1)
    event, = poll['events']
    assert event['kind']=='instance.finished' and not poll['dropped'] and not poll['hasMore']
    e = event['data']
    assert e['instance']==iid and not e['aborted'] and not e['consoleTruncated']
    return result['ok'], e, prompts


def exercise(runtime, root, paths, case, old):
    auto = case in ('auto','pin','pin_missing','manual','manual_missing','manual_bad','automatic_override','bad_json','pin_reset')
    high = case.startswith('ram_')
    answer = {'ram_cancel':0,'ram_continue':1}.get(case)
    data = seed(root,runtime,paths['global'],case)
    with closing(Sidecar(runtime/'lunalauncher-cli.exe',data)) as s:
        iid, = [i['id'] for i in s.ok('instance.list') if i['name']=='L04']
        assert Path(s.ok('instance.info',instance=iid)['gameRoot']).resolve().is_relative_to(root)
        def set_values(scope, **values):
            for k,v in values.items():
                s.ok('settings.set',**scope,key=k,value=v)
        scope = dict(scope='instance',instance=iid)
        def get(key):
            return s.ok('settings.get',**scope,key=key)['value']
        shared = dict(scope='launcher')
        set_values(shared,AutomaticJavaSwitch=auto,AutomaticJavaDownload=False)
        pins = {'17':paths['manual'].as_posix(),'21':'  '+paths['pin'].as_posix()+'  '}
        if case == 'pin_missing':
            pins['21'] = (root/'missing-pin.exe').as_posix()
        value = '{broken' if case=='bad_json' else json.dumps({} if case=='auto' else pins)
        if not old:
            set_values(shared,PinnedJavaPaths=value)
            assert s.ok('settings.get',**shared,key='PinnedJavaPaths')['value']==value
            if case=='pin_reset':
                s.ok('settings.reset',**shared,key='PinnedJavaPaths')
                value = '{}'
        else:
            assert not s.execute('settings.get',**shared,key='PinnedJavaPaths')['ok']
        set_values(scope,OverrideCommands=True,WrapperCommand=f'"{Path(sys.executable).as_posix()}" -B "{(root/"probe.py").as_posix()}"',
                   OverrideMemory=True, MinMemAlloc=64,MaxMemAlloc=131072 if high else 256, LowMemWarning=case!='ram_silent')
        if case in ('manual','manual_missing','automatic_override','manual_bad'):
            selected = root/'missing-manual.exe' if case=='manual_missing' else paths['manual']
            if case=='manual_bad':
                selected = root
            set_values(scope,OverrideJavaLocation=True,AutomaticJava=case=='automatic_override',JavaPath=selected.as_posix())
        client = data/'instances/L04/libraries/client.jar'
        client_hash = digest(client)
        ok,e,prompts = launch(s,iid,answer)
        assert digest(client)==client_hash
        if not old:
            assert s.ok('settings.get',**shared,key='PinnedJavaPaths')['value']==value
        console = e['console']
        marker = root/'probe.json'
        reason = e['reason'].replace(root.as_posix(),'<case>').replace(str(root),'<case>')
        print(case,ok,e['succeeded'],reason,prompts,flush=True)
        if not e['succeeded'] and case not in ('manual_bad','ram_cancel','library_missing','client_changed'):
            print(console[-1300:])
        assert len(prompts)==int(answer is not None), (prompts,reason)
        error = {'library_missing':'Required libraries are missing','client_changed':'The preserved client JAR has changed:',
                 'ram_cancel':'Not enough RAM:', 'manual_bad':'Java path is not valid.'}.get(case)
        assert ok == e['gameStarted'] == e['succeeded'] == marker.exists() == (error is None), (case,reason,console[-650:])
        row = dict(launch_ok=ok,started=e['gameStarted'],success=e['succeeded'],exit=e.get('exitCode'),reason=reason,
                   prompts=prompts,answer=answer,java_check='java.vendor=' in console,auto_log='Compatible Java found at:' in console,
                   pin_warning='Could not find the pinned Java 21 executable:' in console)
        row.update(client_unchanged=True,wrapper=marker.exists(),memory_warning='Not enough RAM' in console)
        assert row['memory_warning']==high
        assert row['pin_warning']==(case=='pin_missing')
        if error:
            assert error in reason and 'exitCode' not in e and not row['java_check'], (reason,console[-600:])
            if case=='library_missing':
                assert not (client.parent/'support.jar').exists()
                assert 'support.jar' in console and 'Missing libraries:' in console
            if case=='ram_cancel':
                assert prompts[0] in reason
            return row
        executable,heap = json.loads(marker.read_text())
        actual = Path(executable).resolve()
        assert actual == Path(get('JavaPath')).resolve() and e['exitCode']==0
        label = next((k for k,v in paths.items() if v==actual),'discovered')
        row.update(java=label,executable=actual.name,java_sha256=digest(actual),version=get('JavaVersion'),heap=heap)
        assert str(row['version']).split('.')[0]=='21' and row['java_check']==(not high), row
        assert sorted(heap)==['-Xms64m','-Xmx131072m' if high else '-Xmx256m'], heap
        if high:
            assert 'L04_HEAP_INTERCEPTED' in console and 'Not enough RAM' in console
        if auto and case!='manual':
            assert row['auto_log'] and str(get('AutomaticJava')).lower()=='true' and str(get('OverrideJavaLocation')).lower()=='true'
            if case in ('pin','manual_missing','automatic_override'):
                assert label=='pin',row
            else:
                assert label not in ('pin','manual'),row
        else:
            assert label==('manual' if case=='manual' else 'global') and not row['auto_log'],row
        return row


def main(mode):
    if not __debug__ or mode not in ('new','old'):
        raise ValueError('Use python -B l04.py new|old with assertions enabled')
    old = mode=='old'
    install = ((ROOT/'../../luna11-base/PrismLauncher' if old else ROOT)/'install-release').resolve()
    exe = install/'lunalauncher-cli.exe'
    jdk = Path(os.environ.get('L04_JDK',r'C:\Program Files\Zulu\zulu-21'))
    with tempfile.TemporaryDirectory(prefix='luna-l04-') as folder:
        tmp = Path(folder)
        runtime = tmp/'runtime'
        version = guard(exe)
        assert version==('11.0.2.0' if old else '12.0.0.0'),version
        before = manifest(install)
        shutil.copytree(install,runtime)
        assert before==manifest(runtime)==manifest(install) and guard(runtime/exe.name)==version
        report = dict(version=version,cli=before[exe.name],files=len(before),script=digest(Path(__file__)),helper=digest(HERE/'l02.py'),
                      manifest=hashlib.sha256(json.dumps(before,sort_keys=True).encode()).hexdigest(),jar=before['jars/JavaCheck.jar'],cases={})
        paths = {}
        for label in ('global','manual','pin'):
            dest = tmp/('jdk '+label)
            for d in ('bin','conf','lib'):
                shutil.copytree(jdk/d,dest/d)
            shutil.copyfile(jdk/'release',dest/'release')
            paths[label] = dest/'bin/java.exe'
            assert digest(paths[label])==digest(jdk/'bin/java.exe')
        cases = ['global','manual','manual_bad','auto','library_missing','client_changed','ram_cancel','ram_continue','ram_silent']
        if not old:
            cases += ['pin','pin_missing','bad_json','manual_missing','automatic_override','pin_reset']
        with patch.dict(os.environ,dict(TMP=folder,TEMP=folder,JAVA_HOME=str(paths['global'].parents[1]),
                JAVA_TOOL_OPTIONS='-Djava.awt.headless=true',JDK_JAVA_OPTIONS='',_JAVA_OPTIONS='',
                LUNA_DISABLE_BACKGROUND_DOWNLOADS='1',PYTHONDONTWRITEBYTECODE='1')):
            for case in cases:
                report['cases'][case]=exercise(runtime,tmp/case,paths,case,old)
    assert report['script']==digest(Path(__file__))
    put(HERE/f'l04-{mode}.json',report)


if __name__=='__main__':
    main(sys.argv[1])
