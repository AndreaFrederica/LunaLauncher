# SPDX-License-Identifier: GPL-3.0-only
"""Verify small-file rate decay and independent recovery in a busy native batch."""
import ctypes as c
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import threading
import time
import uuid

DATA = hashlib.shake_256(b"small-rate").digest(524288)
MODES = ("idle", "direct", "slow", "plain", "busy")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def handle(self):
        try:
            super().handle()
        except (ConnectionAbortedError, ConnectionResetError):
            pass  # Reconnecting clients deliberately abandon slow responses.

    def log_message(self, *args):
        pass

    def do_GET(self):
        mode = self.path[1:]
        header = self.headers.get("Range")
        start, end = 0, len(DATA) - 1
        if header and mode != "plain":
            start, end = map(int, header[6:].split("-"))
            self.send_response(206)
            self.send_header("Content-Range", f"bytes {start}-{end}/{len(DATA)}")
        else:
            self.send_response(200)
        self.send_header("Content-Length", str(end - start + 1))
        self.send_header("ETag", '"small"')
        self.end_headers()
        if end == 0:
            self.wfile.write(DATA[:1])
            return
        hits = self.server.hits[mode]
        hits.append((start, round(time.monotonic() - self.server.begin, 2)))
        if len(hits) > 1:
            self.wfile.write(DATA[start:])
            return
        try:
            if mode == "busy":
                for pos in range(0, len(DATA), 8192):
                    self.wfile.write(DATA[pos:pos+8192])
                    time.sleep(.27)
            elif mode in ("slow", "plain"):
                for pos in range(0, 65536, 4096):
                    self.wfile.write(DATA[pos:pos+4096])
                    time.sleep(1)
            else:
                self.wfile.write(DATA[:32768])
                time.sleep(25)
        except OSError:
            pass


def check(dll, root, server):
    dll.luna_download_init()
    samples = []

    @c.CFUNCTYPE(None, c.c_int, c.c_int, c.c_int64, c.c_int64, c.c_int64, c.c_int)
    def on_event(task, event, downloaded, total, speed, threads):
        if event == 0 and downloaded == 32768 and time.monotonic() - server.begin < 4:
            samples.append(speed)

    dll.luna_download_set_event_callback(on_event)
    dll.luna_download_set_chunk_limit(1)
    dll.luna_download_get_progress_detail.restype = c.c_void_p
    files = [dict(localPath=str(root / m), resumeId=uuid.uuid4().hex, expectedSize=len(DATA),
                  hash=hashlib.sha256(DATA).hexdigest(), singleSmall=True, skipProbe=m == "direct",
                  sources=[dict(url=f"http://127.0.0.1:{server.server_port}/{m}", headers={})])
             for m in MODES]
    server.hits = {m: [] for m in MODES}
    server.begin = time.monotonic()
    task = dll.luna_download_start_v2(json.dumps(files).encode())
    saw_rate = set()
    zero = {}
    while True:
        time.sleep(.1)
        t = time.monotonic() - server.begin
        assert t < 35, server.hits
        ptr = dll.luna_download_get_progress_detail(task)
        try:
            rows = json.loads(c.string_at(ptr))["files"]
        finally:
            dll.luna_free_string(c.c_void_p(ptr))
        for m, row in zip(MODES, rows):
            assert row["threads"] <= 1
            if row["speed"] > 0:
                saw_rate.add(m)
            elif m in saw_rate and row["downloaded"] == 32768:
                zero.setdefault(m, round(t, 2))
        if all(r["state"] >= 5 for r in rows):
            break
    dll.luna_download_release(task)
    dll.luna_download_set_event_callback(None)
    assert any(samples) and samples[-1] == 0, samples
    print("rate events", samples)
    print("requests", server.hits, "zero", zero)
    for m in MODES:
        assert (root / m).read_bytes() == DATA and m in saw_rate, m
        hits = server.hits[m]
        assert len(hits) == (1 if m == "busy" else 2), hits
        if m in ("idle", "direct"):
            assert zero[m] < 2 and hits[1][0] == 32768 and 14.9 <= hits[1][1] < 18
        if m in ("slow", "plain"):
            assert 9.9 <= hits[1][1] < 14
            assert (hits[1][0] > 0) == (m == "slow")


if __name__ == "__main__":
    ThreadingHTTPServer.request_queue_size = 64
    with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            check(c.CDLL(str(Path(sys.argv[1]).resolve())), Path(tmp), server)
        finally:
            server.shutdown()
