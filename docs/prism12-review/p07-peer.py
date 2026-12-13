"""P07 Windows cold positional argument and warm LocalPeer delivery on a private copy."""
import hashlib, json, os, shutil, subprocess, tempfile, threading, time
from pathlib import Path
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit
HERE=Path(__file__).resolve().parent
ROOT=HERE.parents[1]

class Mirror(BaseHTTPRequestHandler):
    def log_message(self,*_): pass
    def do_CONNECT(self): self.server.hits.append('deny:'+self.path); self.send_error(403)
    def do_GET(self):
        path=urlsplit(self.path).path
        self.server.hits.append(path)
        ident=path.rsplit('/',1)[-1]
        if path in ['/v2/project/cold77','/v2/project/warm77']:
            result=dict(id=ident,slug=ident,title='Pack '+ident,project_type='modpack',status='approved')
        elif path.endswith('/version') or path.endswith('/category'):result=[]
        elif path.endswith('/search'):result={'hits':[]}
        else:self.send_error(404);return
        body=json.dumps(result).encode()
        self.send_response(200);self.send_header('Content-Length',str(len(body)));self.end_headers();self.wfile.write(body)


def exercise(runtime,root,mode):
    data=root/mode; data.mkdir()
    for app in ('PrismLauncher','PolyMC','multimc'):(data/f'{app}_nomigrate.txt').touch()
    account={'type':'MSA','active':True,'msa-client-id':'fixture','msa':{'token':'synthetic','refresh_token':'synthetic'},'profile':{'name':'TestFixture','id':'123456789abc4def8123456789abcdef','skin':{'id':'','url':'','variant':''},'capes':[]},'entitlement':{'ownsMinecraft':True,'canPlayMinecraft':True}}
    (data/'accounts.json').write_text(json.dumps(dict(formatVersion=3,accounts=[account])))
    with ThreadingHTTPServer(('127.0.0.1',0),Mirror) as server:
        server.hits=[]; threading.Thread(target=server.serve_forever,daemon=True).start()
        port=server.server_port
        (data/'lunalauncher.cfg').write_text(f'''[General]
Language=en_US
ApplicationTheme=bright
IconTheme=pe_colored
AutoUpdate=false
IgnoreJavaWizard=true
UserAskedAboutAutomaticJavaDownload=true
ModrinthMirror=2
ModrinthMirrorURL=http://p07.invalid/v2
ProxyType=HTTP
ProxyAddr=127.0.0.1
ProxyPort={port}
NetworkRetryLimit=0
DownloadBackend=0
''')
        argv=[runtime/'lunalauncher.exe','--dir',data]
        url='modrinth://modpack/'+mode+'77'
        opts=dict(cwd=runtime,env={**os.environ,'QT_QPA_PLATFORM':'offscreen','LUNA_DISABLE_BACKGROUND_DOWNLOADS':'1'},stdout=subprocess.DEVNULL,stderr=(ROOT/'build-meson-release'/('peer-'+mode+'.log')).open('wb'))
        host=subprocess.Popen(argv+([url] if mode=='cold' else []),**opts)
        try:
            if mode=='warm':
                time.sleep(3);assert host.poll() is None
                peer=subprocess.run(argv+[url],**opts,timeout=12,check=True)
            deadline=time.monotonic()+5
            key='/v2/project/'+mode+'77'
            while key not in server.hits and time.monotonic()<deadline and host.poll() is None:time.sleep(.1)
            time.sleep(.4)
            print(mode,host.poll(),server.hits,flush=True)
            assert host.poll() is None and server.hits.count(key)==1 and not any(s.endswith('.mrpack') for s in server.hits)
            return server.hits.copy()
        finally:
            if host.poll() is None:host.terminate()
            host.wait(timeout=10);server.shutdown()

if __name__=='__main__':
    if not __debug__:raise RuntimeError('Assertions required')
    with tempfile.TemporaryDirectory(prefix='p07-peer-',dir=ROOT/'build-meson-release') as tmp:
        root=Path(tmp);runtime=root/'runtime';shutil.copytree(ROOT/'install-release',runtime)
        (runtime/'lunalauncher_updater.exe').rename(runtime/'disabled-updater')
        report={'sha256':hashlib.sha256((runtime/'lunalauncher.exe').read_bytes()).hexdigest()}
        for mode in ('cold','warm'):report[mode]=exercise(runtime,root,mode)
        (HERE/'p07-peer.json').write_text(json.dumps(report,indent=2)+'\n')
