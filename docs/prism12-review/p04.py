"""Offline P04; run python -B docs/prism12-review/p04.py from the review tree."""
import base64, io, json, os, sys, tempfile, tomllib, zipfile
from pathlib import Path
from PIL import Image
from u02 import snapshot, SOURCES, ROOT, sha
from api_sidecar_smoke import Sidecar

KINDS = ('mods','coremods','nilmods')
REF = 'p04'
JAR = 'Shared.jar'
INDEX = '.index/shared.pw.toml'


def jar(path, kind, version):
    buf = io.BytesIO()
    Image.new('RGB',(32,32),('red','green','blue')[KINDS.index(kind)]).save(buf,format='PNG')
    with zipfile.ZipFile(path,'w') as z:
        z.writestr(zipfile.ZipInfo('fabric.mod.json'),json.dumps(dict(schemaVersion=1, id='p04_'+kind+('_other' if path.name=='Other.jar' else ''), name='Same Name',version=version,icon='p04.png')))
        z.writestr(zipfile.ZipInfo('p04.png'),buf.getvalue())


def fixture(profile):
    instance = profile/'instances'/REF
    game = instance/'.minecraft'
    game.mkdir(parents=True)
    (instance/'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=P04 fixture\n')
    (instance/'mmc-pack.json').write_text(json.dumps(dict(formatVersion=1,components=[dict(uid='net.minecraft',version='1.21.1',important=True)])))
    for i,k in enumerate(KINDS,1):
        folder=game/k
        (folder/'.index').mkdir(parents=True)
        jar(folder/JAR,k,f'{i}.10.0')
        jar(folder/'Other.jar',k,f'{i}.2.0')
        (folder/INDEX).write_text(f'''name = "Same Name"
filename = "{JAR}"
side = "both"
x-prismlauncher-version-number = "{i}.10.0"
[download]
hash-format = "sha256"
hash = "{sha(folder/JAR)}"
url = "https://example.invalid/{k}/Shared.jar"
[update.modrinth]
mod-id = "project-{k}"
version = "file-{k}"
[p04]
kind = "{k}"
''')
    return game



FIELDS = 'id originalFileName fileName enabled name version modId status valid type resolved lockUpdate'.split()


def compact(x):
    out={f:x[f] for f in FIELDS if f in x}
    if 'metadata' in x:
        out['metadata']={f:x['metadata'][f] for f in ('projectId','fileId','filename','version','hash')}
    return out


def color(data):
    with Image.open(io.BytesIO(base64.b64decode(data.split(',')[1]))) as image:
        return image.convert('RGB').getpixel((image.width//2,image.height//2))


def run(label,exe,profile,exercise_lock):
    game=fixture(profile)
    s=Sidecar(exe,profile)
    report=dict(stages={},cold={},updates=[],errors=[],locks=[])
    disabled=set()
    locked=set()
    replaced=False
    def call(method,k,**kw):
        return s.ok('resource.'+method,instance=REF,kind=k,**kw)
    def check(ok,*message):
        if not ok:
            print(label,*message,flush=True)
            report['errors'].append(message)
    def refresh(k):
        report['updates'].append(call('update',k))
    def stage(name):
        pages=report['stages'][name]={}
        for k in (KINDS if len(report['stages'])%2 else reversed(KINDS)):
            i=KINDS.index(k)+1
            full=call('list',k)
            light=call('list',k,includeIcons=False)
            pages[k]=[compact(x) for x in light]
            check({x['id']:compact(x) for x in full}=={x['id']:compact(x) for x in light},name,k,'list mismatch')
            check(all('icon' not in x for x in light),name,k,'unexpected inline icon')
            valid=[x for x in full if x['type']=='archive']
            check(all(x['valid'] and x['resolved'] for x in valid),name,k,'unparsed archive')
            check(len(valid)==2 and {x['originalFileName'] for x in valid}=={JAR,'Other.jar'},name,k,'row set')
            for x in valid:
                base=x['originalFileName']
                indexed=base==JAR
                enabled=not (indexed and k in disabled)
                disk=base if enabled else base+'.disabled'
                path=game/k/disk
                version=f'{i}.10.0' if indexed else ('9.42.123' if replaced and k=='coremods' else f'{i}.2.0')
                expected=dict(id=disk,fileName=disk,enabled=enabled,version=version,name='Same Name',
                    modId='p04_'+k+('' if indexed else '_other'),status='installed' if indexed else 'no-metadata')
                for key,value in expected.items():
                    check(x.get(key)==value,name,k,base,key,x.get(key),value)
                check(path.is_file() and Path(x['path'])==path and x['size']==path.stat().st_size,name,k,base,'disk')
                check(('metadata' in x)==indexed,name,k,base,'metadata presence')
                if indexed:
                    m=x.get('metadata',{})
                    check((m.get('projectId'),m.get('fileId'),m.get('filename'),m.get('version'),m.get('hash'))==
                          ('project-'+k,'file-'+k,JAR,version,sha(path)),name,k,base,'index')
                if label=='new':check(x.get('lockUpdate')==(indexed and k in locked),name,k,base,'lock')
                detail=call('inspect',k,resource=x['id'])
                check(compact(detail)==compact(x) and detail['path']==x['path'],name,k,base,'inspect')
                if not enabled:
                    check(compact(call('inspect',k,resource=base))==compact(x),name,k,'original alias')
                icon=call('icon',k,resource=x['id'])
                check(icon.get('icon')==x.get('icon') and 'icon' in x and color(x['icon'])==((255,0,0),(0,128,0),(0,0,255))[i-1],name,k,base,'icon')
    def lock(k,resource,value,success):
        hashes={kind:sha(game/kind/INDEX) for kind in KINDS}
        result=s.execute('resource.set-update-lock',instance=REF,kind=k,resource=resource,locked=value)
        report['locks'].append(dict(kind=k,resource=resource,locked=value,ok=result['ok'],error=result.get('error')))
        check(result['ok']==success,k,resource,'set-lock',result['ok'])
        for kind in KINDS:
            index=game/kind/INDEX
            if kind!=k or not success:check(sha(index)==hashes[kind],kind,'unexpected index write')
            else:
                data=tomllib.loads(index.read_text(encoding='utf-8'))
                check(data.get('x-prismlauncher-lock-update',False)==value and data['p04']['kind']==kind,kind,'lock disk')
    try:
        for k in KINDS:
            cold=call('list',k,includeIcons=False)
            report['cold'][k]=[compact(x) for x in cold]
            # valid() depends on manifest parsing, not on disk identity.
            archives=[x for x in cold if x['type']=='archive']
            check(len(archives)==2 and {x['id'] for x in archives}=={JAR,'Other.jar'},k,'cold identity')
            for x in archives:
                check(x['fileName']==x['id']==x['originalFileName'] and x['enabled'] and
                      Path(x['path'])==game/k/x['id'] and 'icon' not in x,k,'cold file')
                check(x['status']==('installed' if x['id']==JAR else 'no-metadata'),k,'cold status')
        stage('initial')
        for k in KINDS:
            r=call('disable',k,resource=JAR)
            check(r['changed'] and r['fileName']==JAR+'.disabled',k,'disable')
            disabled.add(k)
            stage('disable-'+k)
        for k in reversed(KINDS):refresh(k)
        stage('rescanned')
        if exercise_lock:
            lock('coremods',JAR,True,False)
            lock('coremods','Other.jar',True,False)
            lock('coremods',JAR+'.disabled',True,True)
            locked.add('coremods')
            stage('locked')
        target=game/'coremods/Other.jar'
        tmp=profile/'Other.jar'
        jar(tmp,'coremods','9.42.123')
        os.utime(tmp,(target.stat().st_mtime+5,)*2)
        os.replace(tmp,target)
        replaced=True
        refresh('coremods')
        stage('replaced')
        s.close()
        s=Sidecar(exe,profile)
        stage('restart')
        if exercise_lock:
            lock('coremods',JAR+'.disabled',False,True)
            locked.clear()
        for k in reversed(KINDS):
            call('enable',k,resource=JAR+'.disabled')
            disabled.remove(k)
            refresh(k)
            stage('enable-'+k)
        for k in KINDS:
            check(not s.execute('resource.inspect',instance=REF,kind=k,resource=JAR+'.disabled')['ok'],k,'stale disabled id')
    finally:s.close()
    return report


def main():
    failed=False
    with tempfile.TemporaryDirectory(prefix='p04-') as td:
        temp=Path(td)
        for label in SOURCES:
            exe,install=snapshot(label,temp)
            for exercise_lock in ([False,True] if label=='new' else [False]):
                case=label+('-lock' if exercise_lock else '')
                report=run(label,exe,temp/('profile-'+case),exercise_lock)
                report['install']=install
                Path(__file__).with_name('p04-'+case+'.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
                print(case,len(report['errors']),'discrepancies',flush=True)
                failed |= bool(report['errors'])
    if failed:raise SystemExit(1)

if __name__=='__main__':main()
