"""L13 offline launch with the same isolated Java fixture as L03."""
from l03 import HERE, ROOT, launch, digest, guard
from pathlib import Path
import tempfile, shutil, os, json

if __name__ == '__main__':
    if not __debug__: raise RuntimeError('Assertions required')
    java = Path(os.environ.get('L03_JAVA',r'C:\Program Files\Zulu\zulu-21\bin\java.exe'))
    guard()
    with tempfile.TemporaryDirectory(prefix='luna-l13-') as temp:
        root = Path(temp)
        runtime = Path(shutil.copytree(ROOT/'install-release',root/'runtime'))
        guard()
        report = dict(cli=digest(runtime/'lunalauncher-cli.exe'))
        for case,expected in [('preload_inherit',['global']),('preload_override',['preload','pre','append','wrap','post']),('preload_fail',['preload'])]:
            result = launch(runtime,root/case,java,case)
            assert [row['phase'] for row in result['trace']]==expected, result
            assert all(row['cwd'] and row['game'] for row in result['trace'])
            assert result['success']==result['java_check']==result['started']==(case!='preload_fail'),result
            if case=='preload_fail': assert '27' in result['reason']
            report[case] = result
        (HERE/'l13.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf8')
