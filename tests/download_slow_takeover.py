# SPDX-License-Identifier: GPL-3.0-only
"""Run against a published NativeAOT Luna.Download library. No external network."""
import ctypes as c
import hashlib
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import sys
import tempfile
import threading
import time

MIB = 1024 * 1024
DATA = hashlib.shake_256(b"slow connection").digest(2 * MIB)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        mode = self.path[1:]
        start, end = map(int, self.headers["Range"][6:].split("-"))
        self.server.requests[mode].append((start, end))
        if 0 < start < MIB and mode in ("reject", "budget"):
            self.send_error(503)
            return
        self.send_response(206)
        self.send_header("Content-Range", f"bytes {start}-{end}/{len(DATA)}")
        self.send_header("Content-Length", str(end - start + 1))
        self.send_header("ETag", '"test"')
        self.end_headers()
        try:
            if start == 0 and end:
                if mode == "idle":
                    self.wfile.write(DATA[:4096])
                    time.sleep(22)
                    return
                chunks = 32 if mode == "budget" else 13
                for pos in range(0, chunks * 4096, 4096):
                    self.wfile.write(DATA[pos:pos + 4096])
                    time.sleep(1)
                start = chunks * 4096
            self.wfile.write(DATA[start:end + 1])
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass


def run(dll, server, root):
    dll.luna_download_init()
    dll.luna_download_set_chunk_limit(2)
    dll.luna_download_get_progress_detail.restype = c.c_void_p
    jobs = {}
    started = {}
    for mode in ("slow", "idle", "reject", "disabled", "below", "budget"):
        path = root / mode
        server.requests[mode] = []
        source = dict(url=f"http://127.0.0.1:{server.server_port}/{mode}", headers={})
        file = dict(localPath=str(path), sources=[source], expectedSize=len(DATA),
                    slowTakeover=mode != "disabled", slowKiB=1 if mode == "below" else 16)
        started[mode] = time.monotonic()
        task = dll.luna_download_start_v2(json.dumps([file]).encode())
        jobs[task] = (mode, path, 0)
        time.sleep(.25)  # Avoid a burst of simultaneous loopback connects on Windows.
    begin = time.monotonic()
    while jobs:
        time.sleep(.05)
        assert time.monotonic() - begin < 60, server.requests
        for task, (mode, path, previous) in list(jobs.items()):
            ptr = dll.luna_download_get_progress_detail(task)
            try:
                row = json.loads(c.string_at(ptr))["files"][0]
            finally:
                dll.luna_free_string(c.c_void_p(ptr))
            assert previous <= row["downloaded"] <= len(DATA) and row["threads"] <= 2, row
            jobs[task] = (mode, path, row["downloaded"])
            if row["state"] < 5:
                continue
            requests = server.requests[mode]
            elapsed = time.monotonic() - started[mode]
            print(mode, round(elapsed, 2), requests)
            if mode == "slow":
                assert 9.9 <= elapsed < 13, elapsed
            if mode == "idle":
                assert 14.9 <= elapsed < 22, elapsed
            assert row["state"] == 5 and path.read_bytes() == DATA, row
            assert requests.count((0, MIB - 1)) == requests.count((MIB, 2 * MIB - 1)) == 1
            extra = [start for start, end in requests if 0 < start < MIB]
            if mode == "budget":
                assert len(extra) == 2 and extra[0] < extra[1]
            elif mode in ("disabled", "below"):
                assert not extra
            elif mode == "idle":
                assert extra == [4096]
            else:
                assert len(extra) == 1 and 0 < extra[0] <= 13 * 4096
            dll.luna_download_release(task)
            del jobs[task]


if __name__ == "__main__":
    ThreadingHTTPServer.request_queue_size = 64
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.requests = {}
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            run(c.CDLL(str(Path(sys.argv[1]).resolve())), server, Path(tmp))
        finally:
            server.shutdown()
