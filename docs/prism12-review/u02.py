"""Run with python -B docs/prism12-review/u02.py on a Windows desktop."""
import ctypes, hashlib, json, os, shutil, subprocess, sys, tempfile, time
from datetime import datetime
from pathlib import Path
from unittest.mock import patch
from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from theme_system_smoke import Sidecar, wait_for_png

OUT = ROOT / 'build-meson-release/u02'
REPORT = Path(__file__).with_name('u02.json')
SOURCES = {'new': 'install-release', 'old': '../../luna11-base/PrismLauncher/install-release'}
STANDARD = '--standard' in sys.argv
if STANDARD:
    OUT = OUT / 'standard'
    REPORT = REPORT.with_name('u02-standard.json')
SCALES = (100, 200) if STANDARD else (100, 150, 200)


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def manifest(root):
    files = {p.relative_to(root).as_posix(): sha(p) for p in sorted(root.rglob('*')) if p.is_file()}
    return dict(files=len(files), cli=files['lunalauncher-cli.exe'], gui=files['lunalauncher.exe'],
                tree=hashlib.sha256(json.dumps(files, sort_keys=True).encode()).hexdigest())


def snapshot(label, temp):
    src = ROOT / SOURCES[label]
    for attempt in range(4):
        runtime = temp / f'{label}-{attempt}'
        try:
            before = manifest(src)
            shutil.copytree(src, runtime)
            after = manifest(src)
            copy = manifest(runtime)
            print(label, attempt, before['tree'], after['tree'], copy['tree'], flush=True)
            if before == after == copy:
                return runtime / 'lunalauncher-cli.exe', dict(source=SOURCES[label], attempt=attempt+1,
                    before=before, after=after, copy=copy, captured=datetime.now().astimezone().isoformat())
        except (OSError, shutil.Error) as exc:
            print(exc, flush=True)
        time.sleep(2)
    raise RuntimeError('No stable snapshot: '+label)


def capture(exe, dest, factor, profile):
    dest.mkdir(parents=True, exist_ok=True)
    env = dict(QT_SCALE_FACTOR=str(factor), QT_SCALE_FACTOR_ROUNDING_POLICY='PassThrough')
    runs = {}
    for case in ('system', 'widgets'):
        args = [sys.executable, '-B', ROOT / f'tests/theme_{case}_smoke.py', '--exe', exe, '--output', dest]
        if case == 'system':
            args.append('--preview')
        result = subprocess.run(args, env={**os.environ, **env}, capture_output=True, text=True, timeout=120)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        runs[case] = dict(exit=result.returncode, stdout=result.stdout.splitlines())
    for icon in ('pe_colored', 'OSX', 'iOS'):
        path = dest / (icon+'.png')
        with patch.dict(os.environ, **env, LUNA_THEME_PREVIEW_CAPTURE=str(path)):
            s = Sidecar(exe, profile / icon)
        try:
            before = s.ok('appearance.state')
            s.ok('appearance.preview', configuration={'mode':'independent', 'theme':'Fusion', 'icons':icon})
            wait_for_png(path)
            assert s.ok('appearance.state') == before
        finally:
            s.close()
    shots = {}
    for p in sorted(dest.glob('*.png')):
        with Image.open(p) as im:
            im.load()
            shots[p.name] = dict(size=im.size, sha256=sha(p), colors=len(im.convert('RGB').getcolors(10000000)))
            assert shots[p.name]['colors'] > 100
    assert len(shots)==5
    return dict(qtFactor=factor, smoke=runs, shots=shots)


def diff(a, b):
    with Image.open(a) as x, Image.open(b) as y:
        assert x.size == y.size
        delta = ImageChops.difference(x.convert('RGB'), y.convert('RGB'))
        r, g, b = delta.split()
        return dict(changed=x.width*x.height-ImageChops.lighter(ImageChops.lighter(r,g),b).histogram()[0], bbox=delta.getbbox())


def main():
    user = ctypes.windll.user32
    assert user.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))
    dpi = user.GetDpiForSystem()
    report = dict(systemDpi=dpi, desktop=[user.GetSystemMetrics(i) for i in (0,1)], installs={}, runs={}, comparisons={})
    with tempfile.TemporaryDirectory(prefix='luna-u02-') as tmp:
        temp = Path(tmp)
        exes = {}
        for label in SOURCES:
            exes[label], report['installs'][label] = snapshot(label, temp)
        for scale in SCALES:
            factor = scale / 100 * (96 / dpi if STANDARD else 1)
            row = report['runs'][scale] = {}
            for label, exe in exes.items():
                dest = temp / 'shots' / label / str(scale)
                row[label] = capture(exe, dest, factor, temp / 'profiles' / label / str(scale))
                print(label, scale, {k:v['size'] for k,v in row[label]['shots'].items()}, flush=True)
                target = OUT / label / str(scale)
                target.mkdir(parents=True, exist_ok=True)
                for name, entry in row[label]['shots'].items():
                    shutil.copy2(dest / name, target / name)
                    assert sha(target / name) == entry['sha256']
            old, new = [OUT / label / str(scale) for label in ('old','new')]
            comparisons = report['comparisons'][scale] = {'old_new': {f:diff(old/f,new/f) for f in row['new']['shots']},
                'new_vs_pe_colored': {f:diff(new/'pe_colored.png', new/f) for f in ('OSX.png','iOS.png')}}
            print(comparisons, flush=True)
            REPORT.write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')

if __name__ == '__main__':
    main()
