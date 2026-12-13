"""Real 300-second MCP prompt deadlines, run both installed versions concurrently."""
import hashlib
import json
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path
import shutil
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
INSTALLS = {'baseline': ROOT.parents[1]/'luna11-base/PrismLauncher/install-release', 'review': ROOT/'install-release'}
sys.path.insert(0, str(ROOT/'tests'))
from api_sidecar_smoke import Sidecar


@contextmanager
def runtime(install):
    with tempfile.TemporaryDirectory(prefix='t05-') as folder:
        root = Path(folder)
        shutil.copytree(install, root/'runtime')
        exe = root/'runtime/lunalauncher-cli.exe'
        yield root, exe, hashlib.sha256(exe.read_bytes()).hexdigest()


def prompt(s, request):
    return s.receive(lambda m: m.get('method') == 'launcher/event' and m['params'].get('requestId') == request
                     and m['params'].get('kind') == 'input', 15)['params']


def expired(install):
    with runtime(install) as (root, exe, sha):
        s = Sidecar(exe, root/'expiry')
        try:
            request = s.start('account.login', type='offline')
            event = prompt(s, request)
            start = time.monotonic()
            assert event['expiresIn'] == 300 and event['interactionId']
            assert s.call('ping') == {}
            print(install.parent.parent.name, sha, 'waiting for native 300s timeout', flush=True)
            reply = s.response(request, timeout=340)
            elapsed = round(time.monotonic()-start, 2)
            assert 283 <= elapsed < 340 and not reply['result']['ok'], (elapsed,reply)
            stale = s.response(s.send('launcher/respond', {'interactionId':event['interactionId'],'value':'Late'}))
            assert stale['error']['code'] == -32602 and s.call('ping') == {}
            again = s.start('account.login', type='offline')
            assert prompt(s, again)['interactionId'] != event['interactionId']
            s.send('notifications/cancelled', {'requestId':again}, notification=True)
            assert not s.response(again)['result']['ok'] and s.call('ping') == {}
            return dict(cli=sha, expiresIn=300, elapsed=elapsed, timeoutResult=reply['result'], late=-32602, nextPrompt='cancelled; ping OK')
        finally:
            s.close()


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions required')
    with ThreadPoolExecutor(2) as pool:
        print(json.dumps(dict(zip(INSTALLS,pool.map(expired, INSTALLS.values()))),ensure_ascii=False,indent=2))
