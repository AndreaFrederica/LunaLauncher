"""L08. Use synthetic localhost metadata, including a newer snapshot than the latest release."""
import os, sys, hashlib, json, runpy, shutil, tempfile, threading, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
fixture = runpy.run_path(str(HERE/'l09-runtime.py'))
BASE = fixture['VERSION']
FOLLOW = 'UseLatestMinecraftVersion'


def setup(server):
    encoded = fixture['encoded']
    meta = json.loads(server.routes[f'/net.minecraft/{BASE}.json'])
    meta['mainClass'] = 'JavaCheck'
    meta['minecraftArguments'] = ''
    meta['compatibleJavaMajors'] = [21]
    meta['mainJar']['downloads']['artifact'].update(sha1=hashlib.sha1(server.client).hexdigest(),size=len(server.client))
    base_data = encoded(meta)
    server.routes[f'/net.minecraft/{BASE}.json'] = base_data
    versions = json.loads(server.routes['/net.minecraft/index.json'])
    versions['versions'][0]['sha256']=hashlib.sha256(base_data).hexdigest()
    for version, kind, date in [('24w01a','snapshot','2024-01-01'),('1.20.2','release','2023-09-21')]:
        row = dict(version=version, type=kind, releaseTime=date+'T00:00:00Z', requires=[])
        meta.update(row)
        meta['mainJar']['name'] = f'com.mojang:minecraft:{version}:client'
        data = encoded(meta)
        server.routes[f'/net.minecraft/{version}.json'] = data
        versions['versions'].append(dict(**row,sha256=hashlib.sha256(data).hexdigest()))
    data = encoded(versions)
    server.routes['/net.minecraft/index.json'] = data
    index = json.loads(server.routes['/index.json'])
    index['packages'][0]['sha256'] = hashlib.sha256(data).hexdigest()
    server.routes['/index.json'] = encoded(index)


def run(exe, root):
    report = {}
    with fixture['Fixture']('l08') as server:
        server.client=(exe.parent/'jars/JavaCheck.jar').read_bytes()
        server.routes['/client.jar']=server.client
        setup(server)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        profile = root/'profile'
        profile.mkdir()
        (profile/'lunalauncher.cfg').write_text('[General]\nLanguage=en_US\nDownloadBackend=0\nAutomaticJavaSwitch=true\nUseDiscreteGpu=false\nRecommendDiscreteGpu=false\nAutomaticJava=false\nAutoUpdate=false\n'
            f'MetaURLOverride={server.origin}/\nResourceURLOverride={server.origin}/\n')
        s = fixture['Sidecar'](exe,profile)
        try:
            s.ok('settings.set', scope='launcher', key='MetaURLOverride', value=server.origin+'/')
            store=json.loads((profile/'instance-stores.json').read_text())['InstanceStores'][0]['id']
            for channel, expected in [('release','1.20.2'),('any','24w01a')]:
                name = 'L08'+channel
                result = s.ok('instance.create', version=BASE, name=name, targetStoreId=store, downloadGameFiles=False)
                folder = Path(result['root'])
                assert folder.resolve().is_relative_to(root)
                def version():
                    pack = json.loads((folder/'mmc-pack.json').read_text(encoding='utf-8-sig'))
                    return next(x['version'] for x in pack['components'] if x['uid']=='net.minecraft')
                def get(key):
                    return s.ok('settings.get', scope='instance', instance=name, key=key)['value']
                for key,value in [(FOLLOW,True),(FOLLOW+'Type',channel),('AutomaticJava',False),('OverrideJavaLocation',True)]:
                    s.ok('settings.set', scope='instance',instance=name,key=key,value=value)
                s.ok('instance.update',instance=name)
                time.sleep(1)
                print(channel,version(),get(FOLLOW),get('OverrideJavaLocation'),server.hits,flush=True)
                assert version()==expected and get(FOLLOW) and get('OverrideJavaLocation')
                args = dict(instance=name,component='net.minecraft',version=BASE,important=True)
                if channel=='release':
                    s.ok('instance.component.set-version', **args)
                else:
                    response=s.call('launcher/execute',{'operation':'neo.task.start','parameters':{'operation':'instance.component.set-version','parameters':args}})
                    assert response['ok'], response
                    task=response['data']
                    deadline=time.monotonic()+20
                    while not task['finished']:
                        assert time.monotonic()<deadline,task
                        time.sleep(.1)
                        task=s.ok('neo.task.status',taskId=task['taskId'])
                    assert task['state']=='succeeded',task
                assert not get(FOLLOW) and version()==BASE
                s.ok('instance.update',instance=name)
                assert not get(FOLLOW) and version()==BASE
                report[channel]=dict(selected=expected,fixedJava=True,pinned=BASE)
            java=Path(os.environ.get('L03_JAVA',r'C:\Program Files\Zulu\zulu-21\bin\java.exe'))
            assert java.is_file()
            for key,value in [(FOLLOW,True),('JavaPath',java.as_posix())]:
                s.ok('settings.set',scope='instance',instance=name,key=key,value=value)
            sub=s.ok('instance.lifecycle.subscribe')['subscriptionId']
            before=list(server.hits)
            request=s.start('instance.launch',instance=name,mode='offline',offlineName='L08Tester')
            launch=s.response(request,timeout=10)
            deadline=time.monotonic()+25
            while not (events:=s.ok('event.poll',subscriptionId=sub)['events']):
                assert time.monotonic()<deadline,launch
                time.sleep(.1)
            event=events[0]['data']
            assert event['succeeded'] and 'java.vendor=' in event['console'], (event['reason'],event['console'][-350:])
            assert server.hits==before and version()==BASE and get(FOLLOW)
            report['offline']=dict(version=version(),javaCheck=True,requests=0)
            report['requests']=server.hits
        finally:
            s.close()
            server.shutdown()
            thread.join()
    return report


if __name__=='__main__':
    if not __debug__: raise RuntimeError('Assertions required')
    with tempfile.TemporaryDirectory(prefix='luna-l08-') as temp:
        root=Path(temp)
        exe=Path(shutil.copytree(fixture['ROOT']/'install-release',root/'runtime'))/'lunalauncher-cli.exe'
        if '--built-cli' in sys.argv:
            shutil.copy2(fixture['ROOT']/'build-meson-release/launcher'/exe.name,exe)
        result=run(exe,root)
        result['cli']=fixture['digest'](exe)
        (HERE/'l08.json').write_text(json.dumps(result,indent=2)+'\n')
