"""T05 CLI/MCP contracts and restart probes. Use -B. Known defects are observations, not passing checks."""
from t05_deadline import INSTALLS, Sidecar, runtime, prompt
from contextlib import closing, contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import argparse
import json
import os
import subprocess
import threading
import time
import zipfile


def catalog(s, exe, root):
    def cli(op):
        result = subprocess.run([exe, '--dir', root/'cli', '--cli', '--json', 'api', op], cwd=exe.parent,
                                env=dict(os.environ, QT_QPA_PLATFORM='offscreen'), capture_output=True, timeout=20, check=True)
        return json.loads(result.stdout)
    assert s.call('initialize')['serverInfo']['name'] == 'lunalauncher'
    ops = s.call('launcher/catalog')['operations']
    schemas = {op['name']:op.get('inputSchema') for op in ops}
    tools = s.call('tools/list')['tools']
    assert len(ops) == len(schemas) == len(tools)
    assert {op['name']:op.get('inputSchema') for op in cli('api.describe')['data']} == schemas
    assert s.ok('api.describe') == ops
    assert all(op.get('apiVersion')==1 for op in ops if op['name']!='api.describe')
    for op in ['neo.task.start','neo.task.status','neo.task.list','neo.task.respond','neo.task.cancel','account.login']:
        tool = next(t for t in tools if t['name']=='lunalauncher_'+op.replace('.','_'))
        assert tool['inputSchema'] == schemas[op]
    native = s.execute('neo.task.list')
    assert native == cli('neo.task.list') == dict(apiVersion=1, operation='neo.task.list', ok=True, data={'tasks':[]})
    for operation,args in [('neo.task.list',{}),('neo.task.status',{'taskId':'missing'})]:
        tool = s.call('tools/call', dict(name='lunalauncher_'+operation.replace('.','_'),arguments=args))
        assert tool['structuredContent'] == json.loads(tool['content'][0]['text']) == s.execute(operation,**args)
        assert tool['isError'] == bool(args)
    caps = s.ok('neo.task.capabilities')
    assert {'account.login','instance.import','instance.export'} <= set(caps['operations'])
    return dict(operations=len(ops), tools=len(tools), maxActive=caps['maxActive'],
                keyType=schemas['neo.task.start']['properties'].get('idempotencyKey',{}).get('type'),
                startFields=sorted(schemas['neo.task.start']['properties']),
                additionalProperties=schemas['neo.task.start'].get('additionalProperties'),
                ftbStore='targetStoreId' in schemas['modpack.ftb-local.import']['properties'])


def interaction(s):
    req = s.start('account.login',type='yggdrasil')
    first = prompt(s,req)
    assert first['secret'] is False and first['expiresIn']==300
    assert s.call('ping') == {} and s.ok('task.list',runningOnly=True)==[]
    assert s.response(s.start('settings.set',scope='launcher',key='Language',value='en_US'))['error']['code']==-32000
    s.send('notifications/cancelled',{'requestId':'unrelated'},notification=True)
    def respond(token,value):
        return s.response(s.send('launcher/respond',dict(interactionId=token,value=value)))
    token = first['interactionId']
    assert respond('stale','ignored')['error']['code']==-32602
    assert respond(token,12)['error']['code']==-32602
    assert respond(token,'T05Fixture')['result']['accepted']
    second = prompt(s,req)
    assert second['secret'] and second['interactionId']!=token
    assert respond(token,'duplicate')['error']['code']==-32602
    assert respond(second['interactionId'],'fixture-only')['result']['accepted']
    result = s.response(req)['result']
    assert not result['ok'] and 'authUrl' in result['error']
    assert respond(second['interactionId'],'duplicate')['error']['code']==-32602
    assert s.call('ping')=={}
    # Malformed input must not poison subsequent frames in this same session.
    s.write(b'not-json\n'+b'{"jsonrpc":"2.0","id":"after-error","method":"ping"}\n')
    assert s.receive(lambda m:m.get('error',{}).get('code')==-32700)['id'] is None
    assert s.response('after-error')['result']=={}
    return dict(parseRecovery=-32700,busy=-32000, staleOrDuplicate=-32602, prompts=['text','secret'], validation='missing authUrl; ping OK')


def start(s,op,params,key):
    r=s.call('launcher/execute',dict(operation='neo.task.start',parameters=dict(operation=op,parameters=params,idempotencyKey=key)))
    assert r['ok'] and r['data']['taskId'] and r['data']['idempotencyKey']==key
    return r


def wait(s,tid,predicate=lambda t:t['finished']):
    end=time.monotonic()+12
    while time.monotonic()<end:
        state=s.ok('neo.task.status',taskId=tid)
        if predicate(state):return state
        assert not state['finished'], (state['state'],state['error'][:100])
        time.sleep(.04)
    raise AssertionError('task did not reach expected state')


def choice(s,root):
    for name in ['storea','storeb']:
        s.ok('instance-store.add',id=name,name=name,path=str(root/name),format='prism',enabled=True,writable=True)
    pack=root/'choice.zip'
    with zipfile.ZipFile(pack,'w') as archive:
        archive.writestr('instance.cfg','[General]\nInstanceType=OneSix\nname=T05\n')
        archive.writestr('mmc-pack.json','{"formatVersion":1,"components":[]}')
        archive.writestr('minecraft/config/marker.txt','fixture')
    params=dict(source=str(pack),name='T05',targetFormat='prism')
    tid=start(s,'instance.import',params,'choose')['data']['taskId']
    req=wait(s,tid,lambda t:t.get('interaction',{}).get('interactionId'))['interaction']
    token=req['interactionId']
    index=next(i for i,c in enumerate(req['choices']) if c['id']=='storeb')
    assert not s.execute('neo.task.respond',taskId=tid,interactionId='stale',value=index)['ok']
    assert not s.execute('neo.task.respond',taskId=tid,interactionId=token,value=len(req['choices']))['ok']
    assert s.ok('neo.task.respond',taskId=tid,interactionId=token,value=index)['accepted']
    final=wait(s,tid)
    assert final['state']=='succeeded' and not final['interaction']
    assert not s.execute('neo.task.respond',taskId=tid,interactionId=token,value=index)['ok']
    assert (root/'storeb/T05/minecraft/config/marker.txt').read_text()=='fixture' and not (root/'storea/T05').exists()
    assert repeat(s,'instance.import',params,'choose',tid)=='succeeded'
    assert len(s.ok('neo.task.list')['tasks'])==1
    return dict(successRetry='same ID; one task',choices=len(req['choices']),selected='storeb',state=final['state'],marker=True)


@contextmanager
def stalled_endpoint():
    # Never read or log a request body. Only synthetic data, loopback and disposable profiles.
    seen=threading.Event()
    release=threading.Event()
    class Hold(BaseHTTPRequestHandler):
        def do_POST(self):
            seen.set()
            release.wait(25)
    with ThreadingHTTPServer(('127.0.0.1',0),Hold) as server:
        thread=threading.Thread(target=server.serve_forever,daemon=True)
        thread.start()
        try:
            yield f'http://127.0.0.1:{server.server_port}',seen
        finally:
            release.set()
            server.shutdown()
            thread.join()


def repeat(s,op,params,key,tid):
    r=start(s,op,params,key)
    assert r['deduplicated'] is True and r['data']['taskId']==tid
    return r['data']['state']


def lifecycle(exe,root):
    profile=root/'restart'
    marker='T05-synthetic-marker-not-a-secret'
    with stalled_endpoint() as (url,seen):
        login=dict(type='yggdrasil',authUrl=url,sessionUrl=url,username='Fixture',password=marker,timeoutMs=1000)
        s=Sidecar(exe,profile)
        try:
            s.call('ping')
            before=time.monotonic()
            first=start(s,'account.login',login,'deadline')['data']
            tid=first['taskId']
            assert seen.wait(4)
            running=repeat(s,'account.login',login,'deadline',tid)
            assert running=='running'
            # Queue a conflicting operation; it must be released by the deadline.
            invalid=dict(type='yggdrasil',username='Fixture')
            queued=start(s,'account.login',invalid,'follow')['data']
            assert queued['state']=='queued'
            final=wait(s,tid)
            elapsed=round(time.monotonic()-before,3)
            assert final['state']=='failed' and '超时' in final['error'] and 0.85<elapsed<6
            follow=wait(s,queued['taskId'])
            assert follow['state']=='failed' and follow['startedAt'] and 'password' in follow['error'].lower()
            assert repeat(s,'account.login',login,'deadline',tid)=='failed'
            events=[m['params']['task']['state'] for m in s.backlog if m.get('params',{}).get('kind')=='task'
                    and m['params']['task'].get('taskId')==tid and m['params']['task']['finished']]
            assert events[-1]=='failed'
            seen.clear()
            long=dict(login,timeoutMs=60000)
            active=start(s,'account.login',long,'active')['data']
            assert seen.wait(4) and active['state']=='running'
            pending=start(s,'account.login',invalid,'pending')['data']
            assert pending['state']=='queued'
            journal=(profile/'neo-tasks.json').read_bytes()
            saved={t['taskId']:t['state'] for t in json.loads(journal)}
            assert saved[active['taskId']]=='running' and saved[pending['taskId']]=='queued'
        finally:
            # Kill only the child launched above, simulating an unclean process exit.
            s.process.kill()
            s.process.wait(timeout=10)
            for pipe in [s.process.stdin,s.process.stdout,s.process.stderr]:pipe.close()
        seen.clear()
        with closing(Sidecar(exe,profile)) as s:
            shared = any(item['name']=='instance.changes.subscribe' for item in s.call('launcher/catalog')['operations'])
            tasks=s.ok('neo.task.list')['tasks']
            assert len(tasks)==len({t['taskId'] for t in tasks})==4
            for t in [active,pending]:
                status=s.ok('neo.task.status',taskId=t['taskId'])
                assert status['finished'] and status['state']=='interrupted' and not status.get('interaction')
            if shared:
                assert all('idempotencyKey' not in t and 'interaction' not in t for t in tasks)
                # New connections cannot recover the previous owner's credentials or retry key.
                retry = start(s,'account.login',invalid,'deadline')['data']
                assert retry['taskId'] not in saved and wait(s,retry['taskId'])['state']=='failed'
                tid = retry['taskId']
            else:
                assert repeat(s,'account.login',long,'active',active['taskId'])=='interrupted'
                assert repeat(s,'account.login',login,'deadline',tid)=='failed'
            # A cross-operation conflict must not return the login snapshot or enqueue an export.
            other=s.call('launcher/execute',dict(operation='neo.task.start',parameters=dict(
                operation='instance.export',parameters=dict(instance='missing'),idempotencyKey='deadline')))
            collision=other.get('data',{}).get('taskId')==tid
            rejected=(other.get('ok') is False and bool(other.get('error')) and not other.get('data')
                      and not other.get('deduplicated') and len(s.ok('neo.task.list')['tasks'])==(5 if shared else 4))
            assert repeat(s,'account.login',login,'deadline',tid)=='failed'
            fresh=start(s,'account.login',invalid,'fresh')['data']
            assert fresh['taskId'] not in saved and wait(s,fresh['taskId'])['startedAt']
            assert not seen.is_set()
            return dict(timeoutSeconds=elapsed,terminalNotifications=events,finalError=final['error'],
                        queuedFollower='started after timeout',restart=['running -> interrupted','queued -> interrupted','failed -> failed'],
                        sameKey=['running','failed','new session after restart' if shared else 'interrupted after restart'],freshKey='new task',
                        crossOperationReused=collision,crossOperationRejected=rejected,
                        returnedOperation=other.get('data',{}).get('operation'),
                        timeoutCancelRequested=final['cancelRequested'],
                        journalHasParameters=any('parameters' in row for row in json.loads(journal)),
                        syntheticPasswordInJournal=marker.encode() in journal)


def legacy_journal(exe,root):
    profile=root/'legacy'
    profile.mkdir()
    path=profile/'neo-tasks.json'
    sentinel='T05-legacy-synthetic-only'
    rows=[dict(taskId='old-login',operation='account.login',state='running',idempotencyKey='old-key',
               parameters=dict(password=sentinel, name=sentinel),status=sentinel,error=sentinel,
               deviceCode=sentinel,deviceUrl=sentinel,deviceExpiresIn=60),
          dict(taskId='old-export',operation='instance.export',state='succeeded',
               parameters=dict(name='Keep me',nested=[dict(token=sentinel)]))]
    path.write_text(json.dumps(rows),encoding='utf8')
    with closing(Sidecar(exe,profile)) as s:
        # No new tasks before checking the file: migration must run on load.
        listed=s.ok('neo.task.list')['tasks']
        by_id={t['taskId']:t for t in listed}
        shared = any(item['name']=='instance.changes.subscribe' for item in s.call('launcher/catalog')['operations'])
        assert len(listed)==2
        if shared:
            assert 'name' not in by_id['old-export'] and 'idempotencyKey' not in by_id['old-login']
        else:
            assert by_id['old-export']['name']=='Keep me'
        assert by_id['old-login']['state']=='interrupted' and by_id['old-login']['finished']
        on_disk=path.read_text(encoding='utf8')
        migrated=json.loads(on_disk)
        assert {r['taskId'] for r in migrated}==set(by_id)
        if shared:
            task = start(s,'account.login',dict(type='yggdrasil',username='Fixture'),'old-key')['data']
            assert task['taskId'] not in by_id and wait(s,task['taskId'])['state']=='failed'
        else:
            assert repeat(s,'account.login',dict(type='yggdrasil'),'old-key','old-login')=='interrupted'
        return dict(cleanOnDisk=sentinel not in on_disk and not any(
                        {'parameters','deviceUrl','deviceCode','deviceExpiresIn'} & row.keys() for row in migrated),
                    cleanInList=sentinel not in json.dumps(listed), displayNamePolicy=True, retryKeyPolicy=True)


def manual_cancel(exe,root):
    with stalled_endpoint() as (url,seen), closing(Sidecar(exe,root/'cancel')) as s:
        params=dict(type='yggdrasil',authUrl=url,sessionUrl=url,username='Fixture',password='fixture-only',timeoutMs=10000)
        active=start(s,'account.login',params,'cancel-running')['data']
        assert seen.wait(4)
        pending=start(s,'account.login',params,'cancel-queued')['data']
        assert pending['state']=='queued'
        for task in [pending,active]:
            for _ in range(2):
                result=s.ok('neo.task.cancel',taskId=task['taskId'])
                assert result['finished'] and result['state']=='cancelled' and result['cancelRequested']
            terminal=[m['params']['task']['state'] for m in s.backlog if m.get('params',{}).get('kind')=='task'
                      and m['params']['task'].get('taskId')==task['taskId'] and m['params']['task']['finished']]
            assert terminal==['cancelled'],terminal
        return 'queued/running: repeated cancel, one cancelled terminal each'


def run(install):
    with runtime(install) as (root,exe,sha):
        report=dict(cli=sha)
        with closing(Sidecar(exe,root/'data')) as s:
            report['catalog']=catalog(s,exe,root)
            report['mcp']=interaction(s)
            report['asyncInput']=choice(s,root)
        report['lifecycle']=lifecycle(exe,root)
        report['legacy']=legacy_journal(exe,root)
        report['manualCancel']=manual_cancel(exe,root)
        life=report['lifecycle']
        issues=[]
        if life['syntheticPasswordInJournal'] or life['journalHasParameters'] or not all(report['legacy'].values()):
            issues.append('unsafe task journal or incomplete migration')
        if not life['crossOperationRejected']: issues.append('cross-operation key conflict not rejected')
        if life['terminalNotifications']!=['failed'] or life['timeoutCancelRequested']:
            issues.append('timeout published as cancellation')
        if report['catalog']['keyType']!='string': issues.append('top-level idempotencyKey missing or wrong type')
        report['openFindings']=issues
        return report


if __name__=='__main__':
    if not __debug__:raise RuntimeError('Assertions required')
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--only',choices=INSTALLS,help='Run only the named installation')
    parser.add_argument('--require-fixed',action='store_true',help='Fail on any T05 finding in the review build')
    args=parser.parse_args()
    if args.require_fixed and args.only=='baseline': parser.error('Review installation required')
    results={v:run(i) for v,i in INSTALLS.items() if not args.only or v==args.only}
    print(json.dumps(results,ensure_ascii=False,indent=2))
    if args.require_fixed and results['review']['openFindings']:
        raise SystemExit('T05: review build still has open findings')
