"""Which way out did the board actually take?

Phase 1.6 exists so that "go out through the C5" is a decision the firmware can
make, not a coincidence. This script is the acceptance check, and it measures
the one thing the firmware cannot fake: which address the far end saw.

The C5 path is a relay (see `docs/SDIO-DATAPATH-DEBUG.md` section 14): the S3
opens a TCP connection to 10.7.0.1:1080 on the C5, names the real destination,
and the C5 dials it with its own station. A peer on this PC therefore proves the
path twice over:

* `egress=default` - the peer sees the board's own LAN address;
* `egress=c5`      - the peer sees the C5's lease, which is an address the S3
                     does not have.

    python tools/egress_check.py
    python -X utf8 tools/egress_check.py --port 8099 --public http://1.1.1.1/

Environment: C5_PASS holds the Wi-Fi password to hand to the C5. Without it the
C5 half is skipped, because the board keeps no credentials of its own.
"""

import argparse
import http.cookiejar
import http.server
import json
import os
import socket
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
    """Records who called, then answers with one line."""

    protocol_version = "HTTP/1.0"

    def do_GET(self):  # noqa: N802 - fixed by http.server
        hits.append((self.client_address[0], self.path))
        body = b"peer saw %s\n" % self.path.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def local_address():
    """The address the board should dial. Not 127.0.0.1: the board is elsewhere."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("192.168.1.1", 53))
        return probe.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        probe.close()


def somebody_already_listening(host, port):
    """A stale server on the same port answers the board and looks like success."""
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

    def call(self, path, body=None, timeout=40):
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
        status, _ = self.call("/api/login", {"user": ADMIN[0], "pass": ADMIN[1]})
        return status == 200

    def status(self):
        return self.call("/api/status")[1]

    def wait_link(self, seconds=60):
        deadline = time.time() + seconds
        while time.time() < deadline:
            st = self.status()
            if (st.get("c5link") or {}).get("ready"):
                return True
            time.sleep(1)
        return False

    def c5_tx(self):
        netif = self.status().get("c5netif") or {}
        return int(netif.get("tx_frames") or 0)

    def own_address(self):
        sta = self.status().get("sta") or {}
        return sta.get("ip") or ""

    def c5_lease(self):
        wifi = self.call("/api/c5/wifi")[1]
        return ((wifi.get("ip") or {}).get("ip") or ""), (wifi.get("sta") or {})

    def join(self, password, seconds=45):
        for _ in range(3):
            status, body = self.call("/api/c5/connect", {"ssid": SSID, "pass": password})
            if status == 200:
                break
            time.sleep(3)
        deadline = time.time() + seconds
        while time.time() < deadline:
            lease, sta = self.c5_lease()
            if sta.get("connected") and lease not in ("", "0.0.0.0"):
                return lease, sta
            time.sleep(3)
        return "", {}


def fetch(board, url, egress):
    quoted = urllib.parse.quote(url, safe="")
    status, body = board.call(f"/api/c5/fetch?url={quoted}&egress={egress}", timeout=40)
    return status, body


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8099)
    ap.add_argument("--peer", default=None, help="address the board should dial (default: this PC)")
    ap.add_argument("--public", default="http://1.1.1.1/", help="a URL no local subnet claims")
    args = ap.parse_args()

    peer_ip = args.peer or local_address()
    if somebody_already_listening(peer_ip, args.port):
        print(f"FAIL: something is already listening on {peer_ip}:{args.port}; the log would be"
              " somebody else's answers")
        return 2

    server = http.server.ThreadingHTTPServer(("0.0.0.0", args.port), Peer)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print(f"peer listening on {peer_ip}:{args.port}")

    board = Board()
    if not board.login():
        print("login failed; nothing to measure")
        return 1
    if not board.wait_link():
        print("the C5 link never reached READY, so there is no second path to test")
        return 1
    own = board.own_address()
    print("link ready, board address", own)

    ok = True

    # 1. The default path: the far end must see the board's own address.
    status, body = fetch(board, f"http://{peer_ip}:{args.port}/probe-default", "default")
    print(f"fetch default: {status} {json.dumps(body)[:180]}")
    time.sleep(1)
    seen_default = [a for a, p in hits if p == "/probe-default"]
    if status != 200 or not seen_default:
        print("FAIL: the default path did not reach this PC")
        ok = False
    elif own and seen_default[-1] != own:
        print(f"FAIL: the peer saw {seen_default[-1]}, not the board's {own}")
        ok = False
    else:
        print(f"  the peer saw {seen_default[-1]} (the board itself)")

    # 2. The C5 path, on the same LAN. This only works as a relay: if the frame
    #    were bridged, the peer would see the board's address again.
    password = os.environ.get("C5_PASS", "")
    if not password:
        print("C5_PASS not set: skipping the relay half")
        print("peer saw:", hits)
        server.shutdown()
        print("EGRESS INCOMPLETE" if not ok else "EGRESS PARTIAL (default only)")
        return 0 if ok else 2

    lease, sta = board.join(password)
    print("c5 wifi", json.dumps({"band": sta.get("band"), "channel": sta.get("channel"), "ip": lease}))
    if not lease:
        print("FAIL: the C5 never got a lease of its own, so it has no address to NAT with")
        server.shutdown()
        print("EGRESS INCOMPLETE")
        return 2

    before = board.c5_tx()
    status, body = fetch(board, f"http://{peer_ip}:{args.port}/probe-c5", "c5")
    after = board.c5_tx()
    print(f"fetch c5: {status} {json.dumps(body)[:180]}")
    print(f"  c5netif tx_frames {before} -> {after}")
    time.sleep(1)
    seen_c5 = [a for a, p in hits if p == "/probe-c5"]
    if after <= before:
        print("FAIL: nothing was handed to the C5 netif")
        ok = False
    elif status != 200 or not seen_c5:
        print("FAIL: the relay answered nothing; the S3 talked to the C5, the C5 did not dial")
        ok = False
    elif seen_c5[-1] != lease:
        print(f"FAIL: the peer saw {seen_c5[-1]}, not the C5's lease {lease}")
        ok = False
    else:
        print(f"  the peer saw {seen_c5[-1]} (the C5, not the board)")

    # 3. Beyond the LAN, where the default route would normally claim the packet.
    status, body = fetch(board, args.public, "c5")
    print(f"fetch c5 {args.public}: {status} {json.dumps(body)[:160]}")
    if status != 200:
        print("NOTE: the relay works on the LAN but not to the internet; check the C5's own signal")
        ok = False

    print("peer saw:", hits)
    server.shutdown()
    print("EGRESS OK" if ok else "EGRESS INCOMPLETE")
    return 0 if ok else 2


if __name__ == "__main__":
    sys.exit(main())
