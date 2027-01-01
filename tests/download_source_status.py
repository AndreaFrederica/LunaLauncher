"""Local NativeAOT checks for single, mixed, failover and cancelled downloads."""
import ctypes as c
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import sys
import tempfile
import threading
import time


class Fixture(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_HEAD(self):
        if self.path == '/slow':
            self.server.started.set()
            self.server.resume.wait(10)
        self.send_response(403 if self.path == '/blocked' else 200)
        self.send_header('Content-Length', '0' if self.path == '/blocked' else '4096')
        self.end_headers()

    def do_GET(self):
        self.do_HEAD()
        if self.path != '/blocked':
            try:
                self.wfile.write(b'x' * 4096)
            except ConnectionError:
                if self.path != '/slow':
                    raise


def main():
    dll = c.CDLL(str(Path(sys.argv[1]).resolve()))
    dll.luna_download_get_progress_detail.restype = c.c_void_p
    dll.luna_free_string.argtypes = [c.c_void_p]
    dll.luna_download_start_v2.argtypes = [c.c_char_p]
    assert dll.luna_download_init() == 0
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(('127.0.0.1', 0), Fixture) as server:
        server.started = threading.Event()
        server.resume = threading.Event()
        threading.Thread(target=server.serve_forever, daemon=True).start()
        base = f'http://127.0.0.1:{server.server_port}/'

        def run(name, groups, expected):
            files = [dict(localPath=str(Path(tmp) / f'{name}-{i}'),
                          sources=[dict(url=base + path) for path in paths])
                     for i, paths in enumerate(groups)]
            task = dll.luna_download_start_v2(json.dumps(files).encode())
            assert task > 0
            if expected == 3:
                assert server.started.wait(5)
                dll.luna_download_abort(task)
                server.resume.set()
            deadline = time.monotonic() + 60
            while dll.luna_download_get_state(task) == 0 and time.monotonic() < deadline:
                time.sleep(.05)
            state = dll.luna_download_get_state(task)
            ptr = dll.luna_download_get_progress_detail(task)
            assert ptr
            try:
                rows = json.loads(c.string_at(ptr))['files']
                assert state == expected, (state, rows)
                for row in rows:
                    if row['state'] == 5:
                        assert Path(row['path']).read_bytes() == b'x' * 4096
                result = [row['sourceStatus'] for row in rows]
                print(name, state, result, flush=True)
                return result
            finally:
                dll.luna_free_string(ptr)
                dll.luna_download_release(task)

        try:
            assert run('single', [['blocked']], 2) == [[403]]
            assert run('mixed', [['ok'], ['blocked']], 2) == [[200], [403]]
            assert run('mirror', [['blocked', 'ok']], 1) == [[403, 200]]
            run('cancel', [['slow']], 3)
        finally:
            server.resume.set()
            server.shutdown()
            dll.luna_download_shutdown()


if __name__ == '__main__':
    main()
