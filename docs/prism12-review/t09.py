"""T09: run on disposable Windows installs only. No build or launcher profile reuse."""
import ctypes
import gzip
import hashlib
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[2]
OLD = ROOT.parents[1] / 'luna11-base/PrismLauncher'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def classic(root):
    path = root / 'launcher/ui/pages/instance/OtherLogsPage.cpp'
    source = path.read_text(encoding='utf8').split('void OtherLogsPage::reload()')[1].split('void OtherLogsPage::on_btnPaste_clicked')[0]
    def ordered(*parts):
        tail = source
        for part in parts:
            _, found, tail = tail.partition(part)
            if not found:
                return False
        return True
    return dict(sha256=sha(path),
                releaseHistory=ordered('m_model->parent() == this', 'm_model->deleteLater()', 'm_model = APPLICATION->logModel.get()',
                                       'm_model->parent() == this', 'm_model->deleteLater()', 'm_model = new LogModel(this)'),
                retainPathForRetry='m_currentFile.clear()' not in source and ordered(
                    '!file.open', 'ui->text->setModel(nullptr)', 'setControlsEnabled(false)', 'ui->btnReload->setEnabled(true)',
                    'QMessageBox::critical', 'arg(m_currentFile, file.errorString())', 'setControlsEnabled(true)'),
                stripBeforeEmpty=ordered(r"line.endsWith('\n')", r"line.endsWith('\r')", 'if (line.isEmpty())', 'return false;'),
                byteAssemblyAndTail=ordered('QByteArray pending;', 'pending.append(block.constData() + start, end - start)',
                                            'handleLine(QString::fromUtf8(pending))', 'pending.clear()', 'if (stop)', 'return false;',
                                            'if (!pending.isEmpty())', 'handleLine(QString::fromUtf8(pending))'),
                stopOnOverflow=ordered('return m_model->isOverFlow();', 'const bool stop = handleLine(', 'if (stop)', 'return false;', 'while (!file.atEnd() && !handleLine('),
                sizeGuard=ordered('file.size() > (1024ll * 1024ll * 12ll)', 'showTooBig();', 'return;'))


def exercise(proc, logs):
    replies = queue.Queue()
    def receive():
        for line in proc.stdout:
            try:
                reply = json.loads(line)
            except ValueError:
                continue
            if 'id' in reply:
                replies.put(reply)
    threading.Thread(target=receive, daemon=True).start()
    seq = 0
    def call(file=None, limit=1048576, failure=False):
        nonlocal seq
        seq += 1
        params = dict(instance='fixture')
        if file:
            params.update(file=file, maxBytes=limit)
        operation = 'instance.log.read' if file else 'instance.log.list'
        proc.stdin.write(json.dumps(dict(jsonrpc='2.0', id=seq, method='launcher/execute',
                                         params=dict(operation=operation, parameters=params))) + '\n')
        proc.stdin.flush()
        reply = replies.get(timeout=30)
        result = reply['result']
        assert reply['id'] == seq and result['ok'] == (not failure), str(reply)[:400]
        return result if failure else result['data']

    plain = '\n第一行\r\n\r\n\n尾行'
    text = 'x' * 16383 + '中文\r\n\n第二行\r\n末行无换行'
    (logs/'a.log').write_bytes(plain.encode())
    (logs/'b.log.gz').write_bytes(gzip.compress(text.encode(), mtime=0))
    files = {item['name']: item['path'] for item in call()}
    a, b = files['a.log'], files['b.log.gz']
    def check(file, expected, limit=1048576, truncated=False):
        data = call(file, limit)
        assert data['content'] == expected and data['truncated'] == truncated and data['compressed'] == file.endswith('.gz')
    check(a, plain)
    check(b, text)
    check(a, plain)
    Path(a).write_bytes(b'reloaded')
    check(a, 'reloaded')
    # Bad CRC beyond the cap distinguishes early termination from decoding the entire stream.
    damaged = bytearray(gzip.compress(b'z' * (2**20 + 65536), mtime=0))
    damaged[-8] ^= 1
    Path(b).write_bytes(damaged)
    check(b, 'z' * 2**20, truncated=True)
    bad = call(b, 2**21, failure=True)
    assert 'deflate' in str(bad), bad
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.restype = ctypes.c_void_p
    handle = kernel.CreateFileW(a, 0x80000000, 0, None, 3, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        locked = call(a, failure=True)
        assert 'Could not read log file' in str(locked), locked
    finally:
        kernel.CloseHandle(ctypes.c_void_p(handle))
    check(a, 'reloaded')
    return dict(requests=seq, switch='plain/gzip/plain', reload='reloaded', emptyAndCRLF='exact',
                utf8Offset=16383, tail='末行无换行', truncatedBytes=1048576, fullRead='deflate error',
                exclusiveLock='open failed; retry passed')


def run(root):
    result = {'classicSourceOnly': classic(root)}
    install = root / 'install-release'
    if not (install/'lunalauncher-cli.exe').is_file():
        return dict(result, api='SKIP: install-release CLI missing')
    with tempfile.TemporaryDirectory(prefix='t09-') as temp:
        runtime = Path(temp)/'runtime'
        shutil.copytree(install, runtime)
        exe = runtime/'lunalauncher-cli.exe'
        result['cliSha256'] = sha(exe)
        data = Path(temp)/'profile'
        inst = data/'instances/fixture'
        logs = inst/'minecraft/logs'
        logs.mkdir(parents=True)
        (inst/'instance.cfg').write_bytes(b'[General]\nInstanceType=OneSix\nname=fixture\n')
        (inst/'mmc-pack.json').write_bytes(b'{"formatVersion":1,"components":[]}')
        with subprocess.Popen([exe, '--mcp', '--dir', data], cwd=runtime, env=dict(os.environ, QT_QPA_PLATFORM='offscreen'),
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              encoding='utf8', creationflags=subprocess.CREATE_NO_WINDOW) as proc:
            try:
                result['api'] = exercise(proc, logs)
            finally:
                proc.stdin.close()
                try:
                    proc.wait(8)
                except subprocess.TimeoutExpired:
                    proc.kill()
    return result


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions required')
    for name, root in [('review', ROOT), ('baseline', OLD)]:
        report = run(root)
        print(name, json.dumps(report, ensure_ascii=False, indent=2), flush=True)
        assert isinstance(report['api'], dict), name
        if name == 'review':
            assert all(report['classicSourceOnly'].values())
