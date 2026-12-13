# SPDX-License-Identifier: GPL-3.0-only
"""Run from the review checkout using Windows Sandbox and local CPython."""
import hashlib, json, os, shutil, subprocess, sys, tempfile, time, uuid
from pathlib import Path
from xml.sax.saxutils import escape

here = Path(__file__).resolve().parent
repo = here.parent.parent

def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def idle():
    cmd = r'''$ErrorActionPreference='Stop'; Get-CimInstance Win32_Process | Where-Object {
      $_.Name -match '^WindowsSandbox(Client|RemoteSession)?\.exe$' -or
      ($_.Name -match '^(meson|ninja|cmake|pythonw?|pixi|robocopy)\.exe$' -and $_.CommandLine -match '\binstall\b|install-release')
    } | Select-Object -ExpandProperty Name'''
    if subprocess.check_output(['powershell.exe','-NoProfile','-Command',cmd]).strip():
        raise RuntimeError('Sandbox or installer busy')

def host():
    idle()
    with tempfile.TemporaryDirectory(prefix='L06-') as tmp:
        root = Path(tmp)
        src, out = root/'input', root/'output'
        src.mkdir(); out.mkdir()
        py = Path(sys.base_prefix)
        shutil.copytree(py/'Lib', src/'Lib', ignore=shutil.ignore_patterns('site-packages','__pycache__','test','idlelib','turtledemo'))
        for pattern in ['python.exe','python3*.dll','vcruntime*.dll','DLLs/*.pyd','DLLs/*.dll']:
            for f in py.glob(pattern): shutil.copy2(f, src)
        shutil.copy2(__file__,src/'run.py')
        shutil.copy2(repo/'tests/api_sidecar_smoke.py',src)
        for label, base in [('old',repo/'../../luna11-base/PrismLauncher'),('new',repo)]:
            idle()
            d = src/label; d.mkdir()
            install = base/'install-release'
            for pattern in ['lunalauncher-cli.exe','*.dll','platforms/*.dll','imageformats/*.dll','iconengines/*.dll','styles/*.dll','tls/*.dll']:
                for f in install.glob(pattern):
                    dest = d/f.relative_to(install)
                    dest.parent.mkdir(exist_ok=True)
                    shutil.copy2(f,dest)
                    assert digest(f)==digest(dest)
            assert (d/'lunalauncher-cli.exe').is_file()
            for name in ['msvcp140','msvcp140_1','msvcp140_2','vcruntime140','vcruntime140_1','concrt140']:
                shutil.copy2(Path(os.environ['SystemRoot'])/'System32'/(name+'.dll'),d)
        idle()
        bundle=root/'bundle'; bundle.mkdir()
        shutil.make_archive(str(bundle/'input'),'gztar',src)
        xml=f'''<Configuration><Networking>Disable</Networking><ClipboardRedirection>Disable</ClipboardRedirection><VGpu>Disable</VGpu>
<MappedFolders><MappedFolder><HostFolder>{escape(str(bundle))}</HostFolder><SandboxFolder>C:\\Bundle</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
<MappedFolder><HostFolder>{escape(str(out))}</HostFolder><SandboxFolder>C:\\Output</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder></MappedFolders>
</Configuration>'''
        uid=str(uuid.uuid4())
        subprocess.run(['wsb.exe','start','--id',uid,'--config',xml,'--raw'],check=True)
        try:
            cmd=r'cmd.exe /c mkdir C:\Input & tar -xf C:\Bundle\input.tar.gz -C C:\Input && C:\Input\python.exe -I -B C:\Input\run.py guest >C:\Output\trace.txt 2>&1 & echo done>C:\Output\done'
            subprocess.run(['wsb.exe','exec','--id',uid,'-r','System','-c',cmd,'--raw'],check=True,timeout=240)
            for _ in range(120):
                if (out/'done').exists(): break
                time.sleep(1)
        finally:
            subprocess.run(['wsb.exe','stop','--id',uid],check=True)
        print((out/'trace.txt').read_text(errors='replace') if (out/'trace.txt').exists() else 'No guest trace')
        if not (out/'done').exists(): raise TimeoutError('Guest did not finish')
        if not (out/'result.json').exists(): raise RuntimeError('Guest failed')
        report = json.loads((out/'result.json').read_text())
        for label in ['old','new']:
            assert report[label]['sha256']==digest(src/label/'lunalauncher-cli.exe')
        (here/'l06-results.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')


def guest():
    if 'systemprofile' not in os.environ['USERPROFILE'].lower() or here!=Path('C:/Input') or not __debug__:
        raise RuntimeError('Guest only')
    sys.path.insert(0,str(here))
    from api_sidecar_smoke import Sidecar
    from contextlib import closing
    from unittest.mock import patch
    def default_backend(cli):
        # Reuse the sidecar transport but omit its mandatory --dir pair.
        popen = subprocess.Popen
        def launch(argv, **kwargs):
            assert argv == [str(cli), '--dir', 'unused', '--mcp']
            return popen([str(cli), '--mcp'], **kwargs)
        with patch.object(subprocess, 'Popen', launch):
            return closing(Sidecar(cli, 'unused'))
    os.environ.update(QT_QPA_PLATFORM='offscreen',LUNA_DISABLE_BACKGROUND_DOWNLOADS='1')
    os.environ.pop('LUNALAUNCHER_DATA_DIR',None)
    root = Path('C:/L06'); root.mkdir()
    roaming = Path(os.environ['APPDATA'])
    report = {}
    cfg = 'lunalauncher.cfg'
    def put(p,text):
        p.parent.mkdir(exist_ok=True,parents=True); p.write_text(text,encoding='utf8')
    def settings(s):
        return {v['key']:v['value'] for v in s.ok('settings.list',scope='launcher')}
    def mark(name):
        print(name,flush=True); passed.append(name)
    for label in ['old','new']:
        print(label,flush=True)
        d = root/label; shutil.copytree(here/label,d)
        cli = d/'lunalauncher-cli.exe'
        passed = []; report[label]={'sha256':digest(cli),'passed':passed}
        def context(expected,*args,env=None):
            r = subprocess.run([cli,'--cli','--print-startup-context',*args],cwd=d,capture_output=True,timeout=15,env=env)
            assert r.returncode==0,(r.returncode,r.stderr[-250:])
            data = json.loads(r.stdout)
            assert Path(data['dataRoot'])==expected,(data,expected)
            return data['instanceId']
        system = roaming/'LunaLauncher'
        portable = d/'UserData'; legacy = d/'portable.txt'; marker = d/'.luna-use-system-data'; custom = d/'.luna-data-dir'
        context(system); put(legacy,'original'); context(d); portable.mkdir(); context(portable)
        put(marker,'system'); context(system)
        profile = root/(label+' 数据'); put(custom,str(profile)+'\n'); ident = context(profile)
        env = dict(os.environ,LUNALAUNCHER_DATA_DIR=str(d/'env'))
        assert context(d/'env',env=env)!=ident
        assert context(profile,'--dir',os.path.relpath(profile,d),env=env)==ident
        assert not list(profile.iterdir())
        mark('system / portable.txt / UserData / force-system / installer / env / relative CLI + stable ID + empty context')
        put(profile/'icons/probe.txt','copy'); put(profile/'excluded.txt','skip')
        with closing(Sidecar(cli,profile)) as s:
            loc=s.ok('startup.data-location'); assert Path(loc['systemPath'])==system and Path(loc['portablePath'])==portable
            r=s.ok('startup.set-data-location',portable=True)
            assert r['restartRequired'] and not r['copied'] and not (portable/'icons/probe.txt').exists()
            assert not any(x.exists() for x in [custom,marker,legacy]) and (d/'portable.txt.disabled').read_text()=='original'
            context(portable)
            assert s.ok('startup.set-data-location',portable=True,copyData=True)['copied']
            assert (portable/'icons/probe.txt').read_text()=='copy' and not (portable/'excluded.txt').exists()
            put(portable/cfg,'[General]\nMinMemAlloc=896\n')
            assert not s.execute('startup.set-data-location',portable=True,copyData=True)['ok']
            assert '896' in (portable/cfg).read_text()
        with default_backend(cli) as s:
            st=s.ok('startup.status')
            assert st['portable'] and Path(st['dataRoot'])==portable and int(settings(s)['MinMemAlloc'])==896
            assert not s.ok('startup.set-data-location',portable=False)['copied'] and marker.is_file()
            context(system); assert (portable/'icons/probe.txt').is_file()
        with default_backend(cli) as s:
            st=s.ok('startup.status')
            assert not st['portable'] and Path(st['dataRoot'])==system
            assert not (system/'icons/probe.txt').exists() and (portable/cfg).exists()
        mark('no-copy / marker replacement / filtered copy / occupied target rejection / real portable and system restarts without --dir')
        source = roaming/'PrismLauncher'; ext = root/(label+' external'); fixture = ext/'l06'
        put(fixture/'instance.cfg','[General]\nConfigVersion=1.3\nInstanceType=OneSix\nname=L06\n')
        put(source/'prismlauncher.cfg',f'[General]\nInstanceDir={ext.as_posix()}\nMinMemAlloc=768\nLanguage=en_US\nNeoUISetupComplete=true\nL06Unknown=keep\nDownloadsDir=personal\n')
        put(source/'assets/same','old'); put(source/'assets/add','new'); put(source/'personal/private','skip')
        put(source/'accounts.json','{"formatVersion":3,"accounts":[]}')
        put(roaming/'PolyMC/polymc.cfg','[General]\n'); put(roaming/'multimc/multimc.cfg','[General]\n')
        def snapshot():
            return {p:digest(p) for base in [source,ext] for p in base.rglob('*') if p.is_file()}
        before = snapshot()
        target=root/(label+' delayed'); target.mkdir(); rel=os.path.relpath(target,d)
        with closing(Sidecar(cli,rel)) as s:
            st=s.ok('startup.status'); assert st['firstRun'] and st['needsSetup'] and Path(st['dataRoot'])==target
            assert [m['name'] for m in st['migrations']]==['PrismLauncher','PolyMC','MultiMC'],st
            assert all(m['canMigrate'] and not m['currentDataExists'] for m in st['migrations'])
            assert not s.execute('startup.complete')['ok'] and not s.execute('startup.migrate',name='missing')['ok']
            for name in ['PolyMC','MultiMC']:
                s.ok('startup.dismiss-migration',name=name); assert (target/(name+'_nomigrate.txt')).is_file()
        assert not (target/cfg).exists() and not (target/'assets/add').exists()
        mark('three deferred candidates / setup blocked / unknown rejected / dismiss persisted without cfg')
        with closing(Sidecar(cli,rel)) as s:
            assert [m['name'] for m in s.ok('startup.status')['migrations']]==['PrismLauncher']
            put(target/'nested/prismlauncher.cfg','[General]\n')
            for invalid in [target,target.parent,target/'nested','relative']:
                assert not s.execute('startup.migrate',source=str(invalid))['ok']
            put(target/'assets/same','local')
            s.ok('settings.set',scope='launcher',key='Language',value='zh_CN')
            s.ok('startup.migrate',name='PrismLauncher')
            assert (target/'PrismLauncher_nomigrate.txt').exists()
            assert not s.ok('startup.status')['setupComplete'] and not s.ok('startup.status')['migrations']
            assert any(x['id']=='l06' for x in s.ok('instance.list'))
            assert int(settings(s)['MinMemAlloc'])==768 and settings(s)['Language']=='zh_CN'
            assert before==snapshot()
            put(target/'instances/l06/keep.txt','preserve')
            put(fixture/'new-only.txt','skip whole existing instance')
            before_repeat=snapshot()
            s.ok('startup.migrate',source=str(source))
            assert (target/'instances/l06/keep.txt').is_file() and not (target/'instances/l06/new-only.txt').exists()
            assert (target/'assets/same').read_text()=='local' and (target/'assets/add').read_text()=='new'
            assert (target/'accounts.json').read_bytes()==(source/'accounts.json').read_bytes()
            assert not list(target.rglob('private')) and before_repeat==snapshot()
        mark('named migration / explicit repeat / live instance + settings / asset + whole-instance conflicts / downloads excluded / source unchanged')
        with closing(Sidecar(cli,target)) as s:
            assert not s.ok('startup.status')['migrations'] and int(settings(s)['MinMemAlloc'])==768
            assert 'L06Unknown=keep' in (target/cfg).read_text(encoding='utf8')
        mark('restart retains migration and unknown key')
    profile = root/'old delayed'; passed=[]; report['roundtrip']=passed
    for label,expected,value in [('new',768,928),('old',928,960),('new',960,992)]:
        with closing(Sidecar(root/label/'lunalauncher-cli.exe',profile)) as s:
            v=settings(s); assert int(v['MinMemAlloc'])==expected and v['Language']=='zh_CN'
            assert any(x['id']=='l06' for x in s.ok('instance.list'))
            s.ok('settings.set',scope='launcher',key='MinMemAlloc',value=value)
        assert 'L06Unknown=keep' in (profile/cfg).read_text(encoding='utf8')
        mark(f'{label}: read {expected}, set {value}, retained instance, language and unknown key')
    Path('C:/Output/result.json').write_text(json.dumps(report))

if __name__=='__main__':
    if not __debug__: raise RuntimeError('Assertions required')
    if sys.argv[1:]==['guest']: guest()
    elif not sys.argv[1:]: host()
