"""Run the pre-existing QtTest binary from a private directory; no build."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from n02 import INSTALL, HERE, ROOT, sha, check_idle

case = 'test_FailedNonRequestInNetJobIsNotCastToRequest'
reports = {}
for version, install in INSTALL.items():
    with tempfile.TemporaryDirectory(prefix='n02-task-') as tmp:
        runtime = Path(tmp)/'qt'
        check_idle()
        shutil.copytree(install, runtime)
        check_idle()
        exe = runtime/'Task_test.exe'
        shutil.copyfile(install.parent/'build-meson-release/tests/Task_test.exe', exe)
        qt = ROOT/'third_party/qt/6.10.1/msvc2022_64/bin/Qt6Test.dll'
        shutil.copyfile(qt,runtime/qt.name)
        proc = subprocess.run([exe,case,'-o','result.txt,txt'],cwd=runtime,timeout=25,capture_output=True,
                              env={**os.environ,'QT_QPA_PLATFORM':'offscreen'})
        lines = (runtime/'result.txt').read_text(errors='replace').splitlines()
        passed = proc.returncode==0 and any('PASS' in s and case in s for s in lines)
        reports[version] = dict(exe=sha(exe), qtTest=sha(qt), exit=proc.returncode, passed=passed,
                                output=[s for s in lines if case in s or s.startswith(('Totals:', 'Config:'))])
        print(version,reports[version])
(HERE/'n02-task.json').write_text(json.dumps(reports,indent=2)+'\n',encoding='utf-8')
assert all(r['passed'] for r in reports.values())

