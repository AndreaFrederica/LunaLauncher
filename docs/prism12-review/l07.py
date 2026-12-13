# SPDX-License-Identifier: GPL-3.0-only
"""L07: compare installed Qt settings backends without launching Java."""
import argparse
from contextlib import closing
import hashlib
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tests'))
from api_sidecar_smoke import Sidecar


def verify(exe, legacy):
    print(exe, hashlib.sha256(exe.read_bytes()).hexdigest())
    names = ['OpenAL', 'GLFW'] if legacy else ['OpenAL', 'GLFW', 'SDL']
    launcher = dict(scope='launcher')
    instance = dict(scope='instance', instance='l07')
    with TemporaryDirectory(prefix='luna-l07-') as folder:
        root = Path(folder)
        dest = root / 'instances/l07'
        dest.mkdir(parents=True)
        (dest / 'instance.cfg').write_text('[General]\nInstanceType=OneSix\nname=l07\n')
        (dest / 'mmc-pack.json').write_text('{"formatVersion":1,"components":[]}')
        defaults, shared, local = {}, {}, dict(OverrideNativeWorkarounds=True)
        for name in names:
            flag, path = 'UseNative' + name, 'Custom' + name + 'Path'
            file = root / ('global 库 ' + name)
            file.touch()
            defaults.update({flag: False, path: ''})
            shared.update({flag: True, path: file.as_posix()})
            local.update({flag: name != 'GLFW', path: (root / ('missing ' + name)).as_posix()})

        def check(scope, expected):
            values = {item['key']: item['value'] for item in s.ok('settings.list', **scope)}
            if legacy:
                assert not {'UseNativeSDL', 'CustomSDLPath'} & values.keys()
            for key, value in expected.items():
                actual = values[key]
                # INI reload exposes boolean values as lowercase text on both builds.
                if isinstance(value, bool) and isinstance(actual, str):
                    assert actual == str(value).lower(), (scope, key, actual, value)
                else:
                    assert type(actual) is type(value) and actual == value, (scope, key, actual, value)

        with closing(Sidecar(exe, root)) as s:
            check(launcher, defaults)
            check(instance, dict(defaults, OverrideNativeWorkarounds=False))
            for key, value in shared.items():
                s.ok('settings.set', **launcher, key=key, value=value)
            check(instance, shared)
            for key, value in local.items():
                s.ok('settings.set', **instance, key=key, value=value)
            check(instance, local)
            check(launcher, shared)
            print('PASS defaults, inheritance, isolated overrides:', names)
        with closing(Sidecar(exe, root)) as s:
            check(instance, local)
            for key in local:
                s.ok('settings.reset', **instance, key=key)
            check(instance, dict(shared, OverrideNativeWorkarounds=False))
            for key in shared:
                s.ok('settings.reset', **launcher, key=key)
            check(launcher, defaults)
            check(instance, defaults)
            print('PASS restart, instance reset, global reset')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--legacy', action='store_true')
    args = parser.parse_args()
    os.environ['LUNA_DISABLE_BACKGROUND_DOWNLOADS'] = '1'
    verify(args.exe.resolve(), args.legacy)

