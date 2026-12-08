"""How fast is each way out, and how long does one small request take?

Phase 1.8 asks for numbers, not for a promise. This script puts a peer on this
PC that will hand out a body of exactly N bytes, then has the board read it
twice: once over its own station (`egress=default`) and once over the C5's
station through the relay (`egress=c5`). The board reports bytes, milliseconds
and kB/s; the peer reports who called, so a wrong path cannot look like a win.

It also times short requests, because "throughput" and "latency" are different
questions: a link can move a megabyte and still make a single request feel slow.

    python tools/egress_check.py            # who carried it (1.6)
    python -X utf8 tools/throughput_check.py
    python -X utf8 tools/throughput_check.py --bytes 131072 --port 8099

Environment: `C5_PASS` holds the Wi-Fi password handed to the C5. Without it the
C5 half is skipped, and the script says so instead of inventing a number.
`BOARD_HOST` and `BOARD_PASS` override the board's address and admin password.
"""

import argparse
import http.cookiejar
import http.server
import json
import os
import socket
import statistics
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

BOARD = os.environ.get("BOARD_HOST", "192.168.1.53")
ADMIN = ("admin", os.environ.get("BOARD_PASS", "iflytek2026"))
SSID = os.environ.get("C5_SSID", "CU_kA5u_5G")

hits = []


class Peer(http.server.BaseHTTPRequestHandler):
    """Serves /<n> as exactly n bytes, and remembers who asked."""

    protocol_version = "HTTP/1.0"

    def do_GET(self):  # noqa: N802 - fixed by http.server
        hits.append((self.client_address[0], self.path))
        size = 1024
        tail = self.path.rsplit("/", 1)[-1].split("?")[0]
        if tail.isdigit():
            size = max(1, min(int(tail), 4 * 1024 * 1024))
        body = (b"0123456789abcdef" * ((size // 16) + 1))[:size]
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
            self.wfile.flush()
        except OSError:
            pass

    def log_message(self, *args):
        pass


def local_address():
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("192.168.1.1", 53))
        return probe.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        probe.close()


def somebody_already_listening(host, port):
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.settimeout(1.0)
    try:
        probe.connect((host, port))
        return True
    except OSError:
        return False
    finally:
        probe.close()


class Board:
    def __init__(self):
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(self.jar))

    def call(self, path, body=None, timeout=140):
        data = None
        headers = {}
        if body is not None:
            data = json.dumps(body).encode()
            headers["Content-Type"] = "application/json"
        req = urllib.request.Request(f"http://{BOARD}{path}", data=data, headers=headers)
        try:
            with self.opener.open(req, timeout=timeout) as resp:
                return resp.status, json.loads(resp.read().decode("utf-8", "replace"))
        except urllib.error.HTTPError as exc:
            raw = exc.read().decode("utf-8", "replace")
            try:
                return exc.code, json.loads(raw)
            except ValueError:
                return exc.code, {"raw": raw}

    def login(self):
        return self.call("/api/login", {"user": ADMIN[0], "pass": ADMIN[1]})[0] == 200

    def status(self):
        return self.call("/api/status")[1]

    def wait_link(self, seconds=60):
        deadline = time.time() + seconds
        while time.time() < deadline:
            if (self.status().get("c5link") or {}).get("ready"):
                return True
            time.sleep(1)
        return False

    def join_c5(self, password, seconds=45):
        for _ in range(3):
            if self.call("/api/c5/connect", {"ssid": SSID, "pass": password})[0] == 200:
                break
            time.sleep(3)
        deadline = time.time() + seconds
        while time.time() < deadline:
            wifi = self.call("/api/c5/wifi")[1]
            lease = (wifi.get("ip") or {}).get("ip") or ""
            if (wifi.get("sta") or {}).get("connected") and lease not in ("", "0.0.0.0"):
                return lease
            time.sleep(3)
        return ""

    def bench(self, url, egress, size):
        quoted = urllib.parse.quote(url, safe="")
        return self.call(f"/api/net/bench?url={quoted}&egress={egress}&bytes={size}", timeout=160)

    def fetch(self, url, egress):
        quoted = urllib.parse.quote(url, safe="")
        return self.call(f"/api/c5/fetch?url={quoted}&egress={egress}", timeout=40)


def report(name, status, body, seen, expect, size):
    ok = status == 200 and body.get("ok") and seen == expect
    line = (f"{name}: {status} bytes={body.get('bytes')} ms={body.get('ms')} "
            f"kBps={body.get('kBps')} source={body.get('source')} peer_saw={seen}")
    print(line if ok else line + f"  <-- expected {expect}")
    return ok, float(body.get("kBps") or 0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8099)
    ap.add_argument("--bytes", type=int, default=65536, help="body size for the throughput runs")
    ap.add_argument("--latency-runs", type=int, default=5)
    args = ap.parse_args()

    size = max(1024, min(args.bytes, 262144))
    peer_ip = local_address()
    if somebody_already_listening(peer_ip, args.port):
        print(f"FAIL: something is already listening on {peer_ip}:{args.port}")
        return 2
    server = http.server.ThreadingHTTPServer(("0.0.0.0", args.port), Peer)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"peer listening on {peer_ip}:{args.port}, body {size} B")

    board = Board()
    if not board.login():
        print("login failed; nothing to measure")
        server.shutdown()
        return 1
    if not board.wait_link():
        print("the C5 link never reached READY")
        server.shutdown()
        return 1
    own = (board.status().get("sta") or {}).get("ip") or ""
    print("board address", own)

    results = {}

    # 1. Throughput, default path.
    status, body = board.bench(f"http://{peer_ip}:{args.port}/{size}", "default", size)
    time.sleep(0.5)
    seen = [a for a, p in hits if p == f"/{size}"]
    ok, kBps = report("bench default", status, body, seen[-1] if seen else None, own, size)
    results["default"] = ok, kBps, body

    # 2. Latency, default path: the same small request a few times.
    lat = []
    for i in range(max(1, args.latency_runs)):
        status, body = board.fetch(f"http://{peer_ip}:{args.port}/small-{i}", "default")
        if status == 200:
            lat.append(int(body.get("ms") or 0))
    if lat:
        print(f"latency default: {len(lat)} runs, median {int(statistics.median(lat))} ms, "
              f"min {min(lat)}, max {max(lat)}")
    results["default_latency"] = lat

    password = os.environ.get("C5_PASS", "")
    if not password:
        print("C5_PASS not set: skipping the C5 half")
        server.shutdown()
        print("THROUGHPUT PARTIAL (default only)")
        return 0 if results["default"][0] else 2

    lease = board.join_c5(password)
    print("c5 lease", lease or "(none)")
    if not lease:
        server.shutdown()
        print("THROUGHPUT INCOMPLETE (the C5 has no lease)")
        return 2

    # 3. Throughput, C5 path.
    status, body = board.bench(f"http://{peer_ip}:{args.port}/{size}", "c5", size)
    time.sleep(0.5)
    seen = [a for a, p in hits if p == f"/{size}"]
    ok, kBps = report("bench c5", status, body, seen[-1] if seen else None, lease, size)
    results["c5"] = ok, kBps, body

    # 4. Latency, C5 path.
    lat_c5 = []
    for i in range(max(1, args.latency_runs)):
        status, body = board.fetch(f"http://{peer_ip}:{args.port}/small-c5-{i}", "c5")
        if status == 200:
            lat_c5.append(int(body.get("ms") or 0))
    if lat_c5:
        print(f"latency c5: {len(lat_c5)} runs, median {int(statistics.median(lat_c5))} ms, "
              f"min {min(lat_c5)}, max {max(lat_c5)}")
    results["c5_latency"] = lat_c5

    server.shutdown()

    good = results["default"][0] and results["c5"][0]
    if results["default"][1] > 0 and results["c5"][1] > 0:
        ratio = results["default"][1] / max(0.1, results["c5"][1])
        print(f"default is {ratio:.1f}x the C5 path")
    print("THROUGHPUT OK" if good else "THROUGHPUT INCOMPLETE")
    return 0 if good else 2


if __name__ == "__main__":
    sys.exit(main())
