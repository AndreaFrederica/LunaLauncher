"""N03: python -B -X utf8 docs/prism12-review/n03.py [new old]."""
from contextlib import contextmanager, ExitStack
from email.utils import formatdate
from hashlib import md5, sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import shutil
import sys
from tempfile import TemporaryDirectory
from threading import Thread
import time
from unittest.mock import patch
from zipfile import ZipFile, ZipInfo

from n02 import HERE, INSTALL, CLI, Sidecar, check_idle, sha, seed as seed_library, good, REL, index as asset_index

DATA = b'N03 inert archive payload\n' * 200
buf = io.BytesIO()
with ZipFile(buf, 'w') as z:
    z.writestr(ZipInfo('fixture/bin/n03.txt'), DATA)
ZIP = buf.getvalue()
ETAG = '"n03-v1"'
MOD = 'Wed, 01 Jan 2020 00:00:00 GMT'
RUNTIME = {'libraries':'libraries/n03.jar', 'fmllibs':'mods/minecraftforge/libs/forge.jar',
           'asset_indexes':'assets/indexes/n03.json', 'translations':'translations/n03.qm'}


def check(report, name, ok, **facts):
    report[name] = {'pass': bool(ok), **facts}
    print(name, bool(ok), flush=True)


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def seed(profile):
    entries = []
    def add(base, rel, eternal, age=7200):
        path = profile/rel
        data = ZIP if base=='java' else DATA
        put(path, data)
        stamp = int(time.time()) - age
        os.utime(path, (stamp, stamp))
        item = dict(base=base, path=path.name, last_changed_timestamp=stamp*1000, md5sum=md5(data).hexdigest(),
                    etag=ETAG, remote_changed_timestamp=MOD, eternal=eternal)
        if not eternal:
            item.update(current_age=0, max_age=600)
        entries.append(item)
    for base,rel in RUNTIME.items():
        add(base,rel,True)
    add('meta','meta/n03.json',False)
    add('ATLauncherPacks','cache/ATLauncherPacks/n03.JAR',True)
    add('java','cache/java/expired.zip',False)
    add('java','cache/java/fresh.zip',False,20)
    add('java','cache/java/eternal.zip',True,365*86400)
    put(profile/'metacache', json.dumps(dict(version='1',entries=entries)).encode())
    return {item['path']:item for item in entries if item['base']=='java'}


def index(profile):
    file = profile/'metacache'
    if not file.exists():
        return {}
    return {e['path']:e for e in json.loads(file.read_bytes())['entries'] if e['base']=='java'}


@contextmanager
def session(exe, profile, temp, persist=True):
    profile.mkdir(exist_ok=True)
    temp.mkdir(exist_ok=True)
    with patch.dict(os.environ, dict(TEMP=str(temp), TMP=str(temp), LUNA_DISABLE_BACKGROUND_DOWNLOADS='1')):
        s = Sidecar(exe,profile)
    try:
        for key,value in dict(DownloadBackend=0, Aria2Enabled=False, CacheDownloadArtifacts=persist).items():
            s.ok('settings.set',scope='launcher',key=key,value=value)
            actual = s.ok('settings.get',scope='launcher',key=key)['value']
            assert str(actual).lower()==str(value).lower(), (key,actual)
        yield s
    finally:
        s.close()


def run(exe, root):
    report, hits = {}, []
    profile, temp = root/'persistent', root/'session-temp'
    initial = seed(profile)
    dates = ('expires','numeric','gmtDate','gmtExpires')
    cache = profile/'cache/java'

    class Handler(BaseHTTPRequestHandler):
        def log_message(self,*_): pass

        def do_GET(self):
            name = self.path[1:]
            etag, mod = self.headers.get('If-None-Match'), self.headers.get('If-Modified-Since')
            status = 304 if etag==ETAG or name=='missing.zip' else 200
            headers = {}
            body = {'library.jar':good, 'assets.json':asset_index}.get(name,ZIP)
            if status==200:
                headers = {'ETag':ETAG, 'Last-Modified':MOD, 'Cache-Control':'public, max-age=600'}
                if name=='age.zip':
                    headers['Age']='600'
                if name=='library.jar':
                    headers['Cache-Control']='max-age=0'
                key = name.removesuffix('.zip')
                if key in dates:
                    del headers['Cache-Control']
                    # Simulate a server 120 s behind: substituting local now gives 480, not 600.
                    stamp = int(time.time())-120
                    headers['Date'] = formatdate(stamp,usegmt=True)
                    headers['Expires'] = formatdate(stamp+600,usegmt=True)
                    if key in ('numeric','gmtExpires'):
                        headers['Date'] = headers['Date'].replace(' GMT',' +0000')
                    if key in ('numeric','gmtDate'):
                        headers['Expires'] = headers['Expires'].replace(' GMT',' +0000')
            hits.append(dict(name=name,status=status, ifNoneMatch=etag,ifModifiedSince=mod,headers=headers))
            self.send_response_only(status)
            for k,v in headers.items():
                self.send_header(k,v)
            if status==200:
                self.send_header('Content-Length',str(len(body)))
            self.end_headers()
            if status==200:
                self.wfile.write(body)

    def install(s, path, name, tag):
        before = len(hits)
        dest = tag+'-'+name
        res = s.execute('java.install', name=dest, downloadType='archive',url=origin+'/'+name+'.zip',
                        checksumType='sha256',checksumHash=sha256(ZIP).hexdigest())
        extracted = any(dest in f.parts and f.read_bytes()==DATA for f in path.rglob('n03.txt'))
        return dict(ok=res['ok'], extracted=extracted, requests=hits[before:],
                    error=str(res.get('error','')).replace(str(root),'<root>').replace(root.as_posix(),'<root>').replace(origin,'<local>')[:250])

    def valid(result, codes):
        return result['ok'] and result['extracted'] and [h['status'] for h in result['requests']]==codes

    def unchanged(name):
        path = cache/name
        return (path.is_file() and path.read_bytes()==ZIP and
                path.stat().st_mtime_ns//1000000==initial[name]['last_changed_timestamp'])

    def listed(s,kind):
        return sorted(e['base']+'/'+e['path'] for e in s.ok('launcher.cache.entries',kind=kind))

    with ThreadingHTTPServer(('127.0.0.1',0),Handler) as server, ExitStack() as stack:
        origin = f'http://127.0.0.1:{server.server_port}'
        Thread(target=server.serve_forever,args=(0.05,),daemon=True).start()
        stack.callback(server.shutdown)
        started = int(time.time())
        with session(exe,profile,temp) as s:
            first = {n:install(s,profile,n,'first') for n in ('expired','fresh','eternal','age',*dates,'missing')}
        saved = index(profile)
        expired = saved.get('expired.zip',{})
        r = first['expired']
        preserved = all(expired.get(k)==initial['expired.zip'][k] for k in ('md5sum','etag','remote_changed_timestamp','max_age','last_changed_timestamp'))
        check(report,'legacy304',valid(r,[304]) and r['requests'][0]['ifModifiedSince']==MOD and preserved
              and unchanged('expired.zip') and started<=expired.get('last_refresh',0)<=time.time(),
              initial=initial['expired.zip'], saved=expired, unchanged=unchanged('expired.zip'), result=r)
        r = first['missing']
        check(report,'missing304',not r['ok'] and not r['extracted'] and bool(r['requests'])
              and all(h['status']==304 for h in r['requests']) and not (cache/'missing.zip').exists()
              and 'missing.zip' not in saved, result=r,indexed='missing.zip' in saved)
        with session(exe,profile,temp) as s:
            second = {n:install(s,profile,n,'second') for n in ('expired','fresh','eternal','age',*dates)}
        final = index(profile)
        check(report,'restart304',valid(first['expired'],[304]) and valid(second['expired'],[]) and unchanged('expired.zip'),
              prior304=valid(first['expired'],[304]),result=second['expired'])
        for name in ('fresh','eternal'):
            key = name+'.zip'
            check(report,name,valid(first[name],[]) and valid(second[name],[]) and unchanged(key)
                  and bool(final.get(key,{}).get('eternal'))==(name=='eternal') and key in final,
                  first=first[name],second=second[name],saved=final.get(key))
        for name in ('age',*dates):
            item = saved.get(name+'.zip',{})
            ok = valid(first[name],[200]) and item.get('max_age')==600
            if name=='age':
                ok = (ok and item.get('current_age')==600 and valid(second[name],[304])
                      and second[name]['requests'][0]['ifModifiedSince']==MOD)
            else:
                ok = ok and valid(second[name],[])
            check(report,name,ok,first=first[name],second=second[name],saved=item)

        library = root/'library'
        seed_library(library,origin,['/library.jar'])
        before = len(hits)
        updates, flags = [], []
        for _ in range(2):
            with session(exe,library,temp,False) as s:
                result = s.execute('instance.update',instance='native')
                if not result['ok']:
                    print(result.get('error'),flush=True)
                updates.append(result['ok'])
            entries = json.loads((library/'metacache').read_bytes())['entries']
            flags.append(any(e['base']=='libraries' and e['path']==REL and e.get('eternal') for e in entries))
        calls = [h for h in hits[before:] if h['name']=='library.jar']
        path = library/'libraries'/REL
        check(report,'makeEternal',all(updates) and all(flags) and len(calls)==1 and calls[0]['status']==200
              and path.is_file() and path.read_bytes()==good, updates=updates, eternal=flags,requests=calls)

        transient = root/'transient'
        with session(exe,transient,temp,False) as s:
            downloads = [install(s,transient,'stage',tag) for tag in ('one','two')]
            copies = [p for p in temp.rglob('stage.zip') if p.read_bytes()==ZIP]
            artifacts = listed(s,'artifacts')
            s.ok('launcher.cache.clear',kind='artifacts',confirm=True)
            retained = all(p.exists() for p in copies)
        check(report,'transient',all(valid(r,[200]) for r in downloads) and len(copies)==2 and retained and not artifacts
              and not index(transient) and not list(temp.rglob('stage.zip')) and not list(transient.rglob('stage.zip')),
              downloads=downloads,liveCopies=len(copies),visible=artifacts,retainedAfterClear=retained,
              remainingAfterExit=len(list(temp.rglob('stage.zip'))),persistent=list(index(transient)))


    def protected():
        return all((profile/rel).is_file() and (profile/rel).read_bytes()==DATA for rel in RUNTIME.values())
    with session(exe,profile,temp) as s:
        meta, art = listed(s,'metadata'), listed(s,'artifacts')
        refused = [base for base,rel in RUNTIME.items() if not s.execute('launcher.cache.remove',base=base,path=Path(rel).name,confirm=True)['ok']]
        guards = not s.execute('launcher.cache.clear',kind='artifacts',confirm=False)['ok'] and not s.execute('launcher.cache.clear',kind='runtime',confirm=True)['ok']
        s.ok('launcher.cache.clear',kind='metadata',confirm=True)
        left = listed(s,'artifacts')
        check(report,'clearMetadata',meta==['meta/n03.json'] and not listed(s,'metadata') and not (profile/'meta/n03.json').exists()
              and art==left and 'ATLauncherPacks/n03.JAR' in left and 'java/eternal.zip' in left
              and (profile/'cache/ATLauncherPacks/n03.JAR').is_file() and (cache/'eternal.zip').is_file() and protected()
              and guards and len(refused)==4,metadata=meta,artifacts=art,after=left,protected=refused,guards=guards)
    with session(exe,profile,temp) as s:
        persisted = listed(s,'artifacts')==art and not listed(s,'metadata')
        s.ok('launcher.cache.clear',kind='artifacts',confirm=True)
        empty = not listed(s,'artifacts') and not listed(s,'metadata')
    with session(exe,profile,temp) as s:
        state = s.ok('launcher.cache.status')
        clean = state['entries']==state['artifacts']['entries']==0
    check(report,'clearArtifacts',persisted and empty and clean and protected() and not list(cache.glob('*.zip'))
          and not (profile/'cache/ATLauncherPacks/n03.JAR').exists() and not index(profile),
          persisted=persisted,emptyAfterRestart=clean,runtimeIntact=protected(),remaining=list(index(profile)))
    reverse = root/'reverse'
    seed(reverse)
    with session(exe,reverse,temp) as s:
        s.ok('launcher.cache.clear',kind='artifacts',confirm=True)
    with session(exe,reverse,temp) as s:
        metadata = listed(s,'metadata')
        archives = listed(s,'artifacts')
    check(report,'artifactsFirst',metadata==['meta/n03.json'] and not archives and not list((reverse/'cache').rglob('*.zip'))
          and not (reverse/'cache/ATLauncherPacks/n03.JAR').exists() and (reverse/'meta/n03.json').read_bytes()==DATA
          and all((reverse/rel).read_bytes()==DATA for rel in RUNTIME.values()), metadata=metadata,artifacts=archives)
    return report


if __name__=='__main__':
    failures = []
    for version in sys.argv[1:] or ('new','old'):
        with TemporaryDirectory(prefix='n03-') as tmp:
            root = Path(tmp)
            src, dest = INSTALL[version],root/'runtime'
            digest = sha(src/CLI)
            idle = check_idle()
            shutil.copytree(src,dest)
            after = check_idle()
            assert sha(src/CLI)==sha(dest/CLI)==digest
            print(version,digest,flush=True)
            cases = run(dest/CLI,root)
            report = dict(cli=digest,qtNetwork=sha(dest/'Qt6Network.dll'),idleBefore=idle,idleAfter=after,cases=cases)
            (HERE/f'n03-{version}.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
            failures.extend((version,k) for k,r in cases.items() if not r['pass'])
    if failures:
        sys.exit(f'Failed expectations: {failures}')

