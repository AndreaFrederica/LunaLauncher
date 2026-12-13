"""P04 minimal repeated-rescan control. Only synthetic, unindexed JARs."""
from p04 import KINDS, REF, JAR, SOURCES, Sidecar, snapshot, jar, sha
import json, tempfile, os
from pathlib import Path


def test(exe,profile):
    instance=profile/'instances'/REF
    game=instance/'.minecraft'
    game.mkdir(parents=True)
    (instance/'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=P04\n')
    (instance/'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
    for k in KINDS:
        (game/k).mkdir()
        for n,v in [(JAR,'1.10.0'),('Other.jar','1.2.0')]:jar(game/k/n,k,v)
    s=Sidecar(exe,profile)
    results={}
    try:
        for k in KINDS:
            folder=game/k
            def call(op,**args):return s.ok('resource.'+op,instance=REF,kind=k,**args)
            def ids():return [x['id'] for x in call('list') if x['type']=='archive']
            def files():return {p.name:sha(p) for p in folder.glob('*.jar*')}
            initial=ids()
            assert len(initial)==2
            for _ in range(2):
                call('update')
                assert set(ids())==set(initial)
            first=ids()[0]
            call('disable',resource=first)
            disk=files()
            result=results[k]=dict(initial=initial,disabled=first,disk=disk,immediate=ids())
            for n in [1,2]:
                call('update')
                result[f'update{n}']=ids()
                assert files()==disk
            result['missing']=sorted(set(disk)-set(result['update2']))
    finally:s.close()
    s=Sidecar(exe,profile)
    try:
        for k in KINDS:
            results[k]['restart']=[x['id'] for x in s.ok('resource.list',instance=REF,kind=k) if x['type']=='archive']
            assert set(results[k]['restart'])==set(results[k]['disk'])
    finally:s.close()
    return results

os.environ['QT_HASH_SEED']='0'  # same QSet traversal seed in both child processes
with tempfile.TemporaryDirectory(prefix='p04-rescan-') as td:
    temp=Path(td)
    evidence={}
    for label in SOURCES:
        exe,install=snapshot(label,temp)
        data=test(exe,temp/('profile-'+label))
        evidence[label]=dict(install=install,pages=data,qtHashSeed=0)
        for k,row in data.items():print(label,k,row['initial'],row['update1'],row['update2'],flush=True)
    Path(__file__).with_suffix('.json').write_text(json.dumps(evidence,indent=2)+'\n')
    if any(set(row[step])!=set(row['disk']) for run in evidence.values() for row in run['pages'].values()
           for step in ('immediate','update1','update2','restart')):
        raise SystemExit(1)
