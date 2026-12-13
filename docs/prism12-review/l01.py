"""L01 offline, copied release + throwaway profiles. python -B docs/prism12-review/l01.py"""
import json, os, re, shutil, tempfile, time, hashlib, subprocess
from contextlib import closing, contextmanager
from pathlib import Path
from unittest.mock import patch
from zipfile import ZipFile
import psutil
from l02 import ROOT, HERE, Sidecar, digest, manifest


def check_install():
    for p in psutil.process_iter(['name','cmdline']):
        if (p.info['name'] or '').lower().split('.')[0] in ('meson','pixi','python','pythonw','cmake','ninja','robocopy','xcopy','windeployqt','node'):
            cmd=' '.join(p.info['cmdline'] or []).lower()
            if re.search(r'\s(?:--)?(?:install|deploy)(?:\s|$)|\binstall-release\b',cmd):
                raise RuntimeError(f'Check install activity: {p.pid}')


def put(path, text):
    path.parent.mkdir(parents=True,exist_ok=True)
    path.write_text(text if isinstance(text,str) else json.dumps(text),encoding='utf8')


def idx(version):
    return dict(formatVersion=1,game='minecraft',versionId=version,name='Managed',files=[],dependencies={'minecraft':'1.21.1'})


def prism(root,iid,tag,name=None,managed=False):
    d=root/iid
    cfg=f'[General]\nInstanceType=OneSix\nname={name or tag}\nnotes={tag}\n'
    if managed:
        cfg+='OverrideJavaLocation=true\nAutomaticJava=false\nJavaPath=LocalPinnedJava\nL01Unknown=preserve\n'
        cfg+='ManagedPack=true\nManagedPackType=modrinth\nManagedPackID=L01pack\nManagedPackName=Managed\nManagedPackVersionID=v1\nManagedPackVersionName=v1\n'
        put(d/'mrpack/modrinth.index.json',idx('v1'))
        put(d/'minecraft/config/version.txt','v1')
    put(d/'instance.cfg',cfg)
    put(d/'mmc-pack.json',dict(formatVersion=1,components=[dict(uid='net.minecraft',version='1.21.1')]))
    put(d/'minecraft/logs/latest.log',tag)
    put(d/'minecraft/saves/fixture/owner.txt',tag)
    return d


def profile(tmp):
    data=tmp/'data'
    put(data/'lunalauncher.cfg','[General]\nLanguage=en_US\nDownloadBackend=0\nDownloadGameFilesDuringInstanceCreation=false\nAutoUpdate=false\nAutomaticJavaDownload=false\nProxyType=HTTP\nProxyAddr=127.0.0.1\nProxyPort=1\nNetworkRetryLimit=0\nNumberOfManualRetries=0\n')
    for x in ('PrismLauncher','PolyMC','multimc'): (data/f'{x}_nomigrate.txt').touch()
    return data


def add(s,key,path,fmt='prism',**kw):
    path.mkdir(parents=True,exist_ok=True)
    return s.ok('instance-store.add',id=key,name=key,path=str(path),format=fmt,enabled=kw.get('enabled',True),writable=kw.get('writable',True))


def rel(tmp,path):
    return Path(path).resolve().relative_to(tmp.resolve()).as_posix()


def visible(s,tmp):
    rows={}
    for i in s.ok('instance.list'):
        ref=i['id']
        assert ref not in rows
        info=s.ok('instance.info',instance=ref)
        obj=s.ok('instance.get',instance=ref)
        assert ref==info['id']==obj['id']
        assert Path(info['root']).resolve()==Path(obj['paths']['root']).resolve()
        rows[ref]=rel(tmp,info['root'])
    return rows


@contextmanager
def update_session(exe,data,report):
    sidecar=Sidecar(exe,data)
    try:
        yield sidecar
    finally:
        try:
            sidecar.close()
        except AssertionError as error:
            if 'timeoutSeconds' not in report or str(error)!='Sidecar failed to exit on stdin EOF':
                raise
            report['forcedKillAfterEOF']=True


def managed(exe,tmp,kind):
    data=profile(tmp); base=data/'instances'; other=tmp/'Store B'
    src=prism(base if kind=='primary' else other,'Managed','B2',managed=True)
    if kind!='unindexed': put(src/'mrpack/overrides.txt','config/version.txt\n')
    jar=tmp/'local.jar'
    with ZipFile(jar,'w') as z: z.writestr('l01.txt','inert')
    index=idx('v2')
    if kind!='empty':
        index['files']=[dict(path='mods/local.jar',fileSize=jar.stat().st_size,hashes={'sha512':hashlib.sha512(jar.read_bytes()).hexdigest()},downloads=[jar.as_uri()])]
    with ZipFile(tmp/'v2.mrpack','w') as f:
        f.writestr('modrinth.index.json',json.dumps(index))
        f.writestr('overrides/config/version.txt','v2')
    def files():
        out={}
        for loc in (base/'Managed',other/'Managed'):
            if not loc.exists(): continue
            def read(key):
                path=loc/key
                return path.read_text(encoding='utf8') if path.is_file() else None
            cfg=read('instance.cfg') or ''
            out[rel(tmp,loc)]={'config':read('minecraft/config/version.txt'),'save':read('minecraft/saves/fixture/owner.txt'),
                'index':json.loads(read('mrpack/modrinth.index.json') or '{}').get('versionId'),
                'customSettings':all(v in cfg.splitlines() for v in ('name=B2','notes=B2','JavaPath=LocalPinnedJava','L01Unknown=preserve')),
                'managedVersion':next((line.split('=',1)[1] for line in cfg.splitlines() if line.startswith('ManagedPackVersionID=')),None),
                'jar':(loc/'minecraft/mods/local.jar').is_file() and digest(loc/'minecraft/mods/local.jar')==digest(jar)}
        return out
    if kind=='sentinel': put(base/'Managed/minecraft/config/version.txt','UNRELATED')
    r={'initialFiles':files()}
    with update_session(exe,data,r) as s:
        add(s,'store-b',other)
        r['before']=visible(s,tmp)['Managed']
        assert r['before']==rel(tmp,src)
        args=dict(instance='Managed',source=str(tmp/'v2.mrpack'),versionId='v2')
        op='instance.managed-pack.update'
        assert not s.execute(op,**args,confirm=False)['ok'] and files()[r['before']]['config']=='v1'
        rid=s.start(op,**args,confirm=True)
        try:
            reply=s.receive(lambda m:m.get('id')==rid or m.get('params',{}).get('kind')=='input',timeout=12 if kind=='empty' else 30)
        except AssertionError as e:
            if 'timed out' not in str(e) or kind!='empty': raise
            r['pass']=False
            r['timeoutSeconds']=12
            r['staged']=len(list(base.glob('.tmp/*/mrpack/modrinth.index.json')))
            r['inputs']=sum(m.get('params',{}).get('kind')=='input' for m in s.backlog)
            r['live']=s.process.poll() is None
            r['files']=files()
            s.send('notifications/cancelled',{'requestId':rid},notification=True)
            try: r['cancelReply']=s.response(rid,timeout=3)['result']['ok']
            except AssertionError: r['cancelReply']=None
            return r
        assert 'result' in reply,reply.get('method')
        result=reply['result']
        r['updated']=result.get('data',{}).get('updated',False)
        if not result['ok']: r['error']=result.get('error','').replace(str(tmp),'TMP').replace(tmp.as_posix(),'TMP')
        r['immediate']=visible(s,tmp)['Managed']
        time.sleep(.6)
        r['settled']=visible(s,tmp)['Managed']
    r['files']=files()
    r['stagingAfterExit']=sum(len(list(root.glob('.tmp/*'))) for root in (base,other))
    with closing(Sidecar(exe,data)) as s:
        r['restart']=visible(s,tmp)['Managed']
        r['restartLog']=s.execute('instance.log.read',instance='Managed',file='latest.log').get('data',{}).get('content')
    record=r['files'][r['before']]
    r['pass']=(r['updated'] and r['before']==r['settled']==r['restart'] and
               record['customSettings'] and record['config']==record['index']==record['managedVersion']=='v2' and
               record['jar']==(kind!='empty') and record['save']==r['restartLog']=='B2' and
               set(r['files'])==set(r['initialFiles']) and
               all(r['files'][key]==value for key,value in r['initialFiles'].items() if key!=r['before']))
    return r


def identities(exe,tmp):
    data=profile(tmp); a,b=tmp/'A',tmp/'B'
    for root,label in ((a,'A'),(b,'B')):
        prism(root,'Twin',label+'-shadow')
        prism(root,label+'-only',label+'-visible','Shared')
    r={}
    with closing(Sidecar(exe,data)) as s:
        add(s,'store-a',a); add(s,'store-b',b)
        add(s,'alias',a/'..'/'A')
        r['registered']=[st['id'] for st in s.ok('instance-store.list')['stores'] if Path(st['path']).resolve() in (a,b)]
        assert r['registered']==['store-a','store-b']
        r['before']=visible(s,tmp)
        for key in ('A','B'):
            assert s.ok('instance.log.read',instance=key+'-only',file='latest.log')['content']==key+'-visible'
        r['ambiguousDisplay']=rel(tmp,s.ok('instance.info',instance='Shared')['root'])
        s.ok('instance.rename',instance='B-only',name='B-renamed')
        s.ok('instance.group',instance='B-only',group='B-group')
        assert s.ok('instance.info',instance='A-only')['name']=='Shared'
        s.ok('instance.group',instance='Twin',group='A-group')
        s.ok('instance-store.update',id='store-a',name='store-a',path=str(a),format='prism',enabled=False,writable=True)
        r['disabled']=visible(s,tmp)
        alias=next(k for k,v in r['before'].items() if v=='B/Twin')
        assert alias!='Twin' and r['disabled'].get(alias)=='B/Twin' and 'Twin' not in r['disabled']
        info=s.ok('instance.info',instance=alias)
        r['shadowGroup']=info['group']
        r['shadowLog']=s.ok('instance.log.read',instance=alias,file='latest.log')['content']
        s.ok('instance.rename',instance=alias,name='Using-prior-ID')
        add(s,'store-a',a)
        r['enabledAgain']=visible(s,tmp)
        assert r['enabledAgain'][alias]=='B/Twin' and r['enabledAgain']['Twin']=='A/Twin'
        r['enabledName']=s.ok('instance.info',instance='Twin')['name']
    r['renameWrites']=[x.name for x in (a,b) if 'Using-prior-ID' in (x/'Twin/instance.cfg').read_text()]
    with closing(Sidecar(exe,data)) as s:
        r['restart']=visible(s,tmp)
        assert r['restart'][alias]=='B/Twin' and r['restart']['Twin']=='A/Twin'
        assert s.ok('instance.info',instance='Twin')['group']=='A-group'
        item=s.ok('instance.info',instance='B-only')
        assert (item['name'],item['group'])==('B-renamed','B-group')
        s.ok('instance-store.remove',id='store-a')
        r['removed']=visible(s,tmp)
        assert (a/'Twin/instance.cfg').exists() and r['removed'][alias]=='B/Twin'
        assert r['renameWrites']==['B'] and r['shadowLog']=='B-shadow'
    r['uniqueRoundtrip']=True
    return r


def transfers(exe,tmp):
    data=profile(tmp); a,b=tmp/'A',tmp/'B'
    for name in ('Move','Copy','Conflict','Locked','BadMode'): prism(a,name,'A-'+name)
    prism(b,'Conflict','B-Conflict')
    r={}
    with closing(Sidecar(exe,data)) as s:
        add(s,'store-a',a); add(s,'store-b',b); add(s,'ro',tmp/'RO',writable=False); add(s,'off',tmp/'Off',enabled=False)
        def transfer(key,target,mode): return s.execute('instance.store-transfer',instance=key,targetStoreId=target,mode=mode)
        for label,key,target in [('same','Move','store-a'),('exists','Conflict','store-b'),('readonly','Locked','ro'),('disabled','Locked','off')]:
            r[label]=not transfer(key,target,'move')['ok']
            assert r[label] and (a/key/'instance.cfg').exists()
        assert (b/'Conflict/minecraft/logs/latest.log').read_text()=='B-Conflict'
        for key in ('Move','Copy'):
            response=transfer(key,'store-b',key.lower())
            assert response['ok'] and Path(response['data']['destination']).resolve()==b/key
            assert (b/key/'minecraft/logs/latest.log').read_text()=='A-'+key
            assert (a/key).exists()==(key=='Copy')
        s.ok('instance.rename',instance='Move',name='Moved-name')
        r['badMode']=transfer('BadMode','store-b','invalid')['ok']
        r['badModeCopied']=(b/'BadMode/instance.cfg').exists()
        r['visible']=visible(s,tmp)
        r['copyRoots']=[v for v in r['visible'].values() if v.endswith('/Copy')]
    with closing(Sidecar(exe,data)) as s:
        r['restart']=visible(s,tmp)
        assert r['restart']['Move']=='B/Move' and s.ok('instance.info',instance='Move')['name']=='Moved-name'
        s.ok('instance-store.remove',id='store-a')
        r['afterRemove']=visible(s,tmp)
    return r


def creation(exe,tmp):
    data=profile(tmp); a,b=tmp/'A',tmp/'B'
    prism(a,'Clash','A-client')
    with closing(Sidecar(exe,data)) as s:
        add(s,'store-a',a); add(s,'store-b',b)
        def create(name):
            result=s.execute('instance.create',type='server',name=name,targetStoreId='store-b',executable='java',arguments=['-jar','server.jar'])
            d=result.get('data',{})
            return dict(ok=result['ok'],id=d.get('id'),name=d.get('name'),root=rel(tmp,d['root']) if 'root' in d else None)
        r={'unique':create('Fresh'),'sameRoot':create('Fresh'),'crossRoot':create('Clash')}
        r['visible']=visible(s,tmp)
        r['targetFolders']=sorted(p.name for p in b.iterdir() if (p/'instance.cfg').exists())
        assert r['unique']['root']=='B/Fresh' and r['sameRoot']['root']=='B/Fresh(1)'
        assert (a/'Clash/minecraft/logs/latest.log').read_text()=='A-client'
    with closing(Sidecar(exe,data)) as s:
        r['restart']=visible(s,tmp)
    return r


def vanilla(exe,tmp):
    data=profile(tmp); r={}
    with closing(Sidecar(exe,data)) as s:
        for label in ('V1','V2'):
            root=tmp/label
            folder=root/'versions/1.20.1'
            put(folder/'1.20.1.json',dict(id='1.20.1',type='release'))
            put(folder/'1.20.1.jar','dummy')
            add(s,label,root,'vanilla-compatible')
        for label in ('V1','V2'):
            desc,=s.ok('vanilla-instance.list',storeId=label)['instances']
            r[label]=desc['id']
        assert r['V1']!=r['V2']
        r['visible']=visible(s,tmp)
    with closing(Sidecar(exe,data)) as s:
        r['restart']=visible(s,tmp)
        assert r['restart']==r['visible'] and len(r['restart'])==2
    return r


def main():
    if not __debug__: raise RuntimeError('Run without -O')
    install=ROOT/'install-release'
    with tempfile.TemporaryDirectory(prefix='luna-l01-') as td:
        tmp=Path(td); runtime=tmp/'runtime'
        check_install()
        shutil.copytree(install,runtime)
        files=manifest(runtime)
        assert files==manifest(install)
        check_install()
        exe=runtime/'lunalauncher-cli.exe'
        version=subprocess.check_output(['powershell.exe','-NoProfile','-Command','(Get-Item -LiteralPath $env:L01_EXE).VersionInfo.ProductVersion'],env={**os.environ,'L01_EXE':str(exe)},creationflags=subprocess.CREATE_NO_WINDOW).decode().strip()
        assert version=='12.0.0.0',version
        print(version,len(files),digest(exe),flush=True)
        env={key:str(tmp/key) for key in ('APPDATA','LOCALAPPDATA','USERPROFILE','HOME','TEMP','TMP')}
        for path in env.values(): Path(path).mkdir()
        with patch.dict(os.environ,{**env,'PYTHONDONTWRITEBYTECODE':'1','HTTP_PROXY':'http://127.0.0.1:1','HTTPS_PROXY':'http://127.0.0.1:1'}):
            report=dict(version=version,cli=digest(exe),matched=len(files),manifest=hashlib.sha256(json.dumps(files,sort_keys=True).encode()).hexdigest(),script=digest(Path(__file__)),cases={})
            for name,func in [('primary',managed),('secondary',managed),('sentinel',managed),('unindexed',managed),('identities',identities),('transfers',transfers),('creation',creation),('vanilla',vanilla),('empty',managed)]:
                print(name,flush=True)
                try:
                    result=func(exe,tmp/name,name) if func==managed else func(exe,tmp/name)
                except Exception as error:
                    import traceback
                    traceback.print_exc(limit=3)
                    result={'harnessError':type(error).__name__}
                print(result,flush=True)
                report['cases'][name]=result
    cases=report['cases']
    failures=[name for name,row in cases.items() if 'harnessError' in row]
    findings=[name+':update' for name,row in cases.items() if row.get('pass') is False]
    findings.extend(name+':staging' for name,row in cases.items() if row.get('stagingAfterExit'))
    if cases['identities'].get('shadowGroup')=='A-group': findings.append('identities:groupLeak')
    transfer=cases['transfers']
    if transfer.get('badMode') or transfer.get('badModeCopied'): findings.append('transfers:invalidMode')
    if 'restart' in transfer and 'B/Copy' not in transfer['restart'].values(): findings.append('transfers:hiddenCopy')
    clash=cases['creation'].get('crossRoot',{})
    if clash.get('ok') and (not clash['id'] or clash['root'] not in cases['creation']['restart'].values()): findings.append('creation:missingIdentity')
    report.update(harnessErrors=failures,findings=findings)
    (HERE/'l01-after.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n',encoding='utf8')

    print('Harness errors:',failures,'Findings:',findings)
    return 2 if failures else int(bool(findings))


if __name__=='__main__': raise SystemExit(main())
