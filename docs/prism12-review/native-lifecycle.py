"""Exercise the installed NativeAOT ABI against a private loopback server."""
import ctypes as c
from hashlib import sha1
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from threading import Event, Thread

payload = b'luna' * 16384
started = Event()
resume = Event()
terminal = Event()
events = []


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        if self.path == '/cancel':
            started.set()
            resume.wait(10)
        try:
            self.wfile.write(payload)
        except ConnectionError:
            pass


@c.CFUNCTYPE(None, c.c_int, c.c_int, c.c_int64, c.c_int64, c.c_int64, c.c_int)
def callback(task, kind, done, total, speed, threads):
    events.append((task, kind, speed, threads))
    if kind:
        terminal.set()


dll = c.CDLL(str(Path(sys.argv[1]).resolve()))
dll.luna_download_get_progress_detail.restype = c.c_void_p
dll.luna_free_string.argtypes = [c.c_void_p]
dll.luna_download_set_event_callback.argtypes = [c.c_void_p]
assert dll.luna_download_init() == 0
dll.luna_download_set_event_callback(callback)
with ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server, TemporaryDirectory() as temp:
    Thread(target=server.serve_forever, daemon=True).start()
    try:
        for name, count, state in [('single', 1, 1), ('batch', 3, 1), ('cancel', 1, 3), ('wrong-hash', 1, 2)]:
            terminal.clear()
            url = f'http://127.0.0.1:{server.server_port}/{name}'
            files = [dict(localPath=str(Path(temp) / f'{name}-{i}'), expectedSize=len(payload),
                          hash=sha1(payload).hexdigest() if state != 2 else '0' * 40,
                          sources=[dict(url=url)]) for i in range(count)]
            task = dll.luna_download_start_v2(json.dumps(files).encode())
            assert task > 0
            if state == 3:
                assert started.wait(5)
                dll.luna_download_abort(task)
                resume.set()
            assert terminal.wait(30), name
            assert dll.luna_download_get_state(task) == state, name
            assert dll.luna_download_wait(task) == state - 1, name
            ptr = dll.luna_download_get_progress_detail(task)
            assert ptr
            try:
                detail = json.loads(c.string_at(ptr))
            finally:
                dll.luna_free_string(ptr)
            assert detail['state'] == state and len(detail['files']) == count, detail
            assert all(f['speed'] == f['threads'] == 0 for f in detail['files']), detail
            for item in files:
                path = Path(item['localPath'])
                if state == 1:
                    assert path.read_bytes() == payload
                else:
                    assert not path.exists(), path
            dll.luna_download_release(task)
            assert dll.luna_download_get_state(task) == -1
            assert not dll.luna_download_get_progress_detail(task)
            assert dll.luna_download_wait(task) == 1
            reports = [event[1:] for event in events if event[0] == task]
            print(name, reports[-1], flush=True)
            assert [event for event in reports if event[0]] == [(state, 0, 0)] and reports[-1][0] == state, reports
    finally:
        resume.set()
        dll.luna_download_set_event_callback(None)
        server.shutdown()
