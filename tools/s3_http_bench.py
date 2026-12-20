"""Bounded local HTTP benchmark. Does not follow redirects, save bodies or use proxies.

Timeout model (B0):
  --timeout is the end-to-end deadline for one request (seconds).
  --idle-timeout is the per-socket-I/O inactivity limit (default: same as --timeout).
A request fails with error "deadline" when the end-to-end budget is exceeded (including
a server that drips bytes fast enough to beat the idle limit) and with "idle_timeout"
when one socket operation stalls past --idle-timeout while budget remains.
"""
import argparse
from collections import Counter
import hashlib
import http.client
import ipaddress
import json
import math
import os
import ssl
from pathlib import Path
import threading
from concurrent.futures import ThreadPoolExecutor
from time import perf_counter
from urllib.parse import urlsplit


class _DeadlineExceeded(Exception):
    pass


class Client:
    """One connection owner. strategy is "close" (one connection per request) or "keepalive"."""

    def __init__(self, url, timeout, expected=None, *, idle_timeout=None, strategy="close",
                 headers=None, method="GET", body=None, ssl_context=None):
        if strategy not in ("close", "keepalive"):
            raise ValueError("strategy must be close or keepalive")
        self.url = urlsplit(url) if isinstance(url, str) else url
        self.timeout = float(timeout)
        self.idle_timeout = float(idle_timeout if idle_timeout is not None else timeout)
        if self.timeout <= 0 or self.idle_timeout <= 0:
            raise ValueError("timeouts must be positive")
        self.expected = expected
        self.headers = dict(headers or {})
        self.method, self.body, self.ssl_context = method, body, ssl_context
        self.strategy = strategy
        self.conn = None
        self.connections_opened = 0
        self.connections_reused = 0

    def close(self):
        if self.conn is not None:
            try:
                self.conn.close()
            except Exception:
                pass
            self.conn = None

    def _new_connection(self, limit):
        if self.url.scheme == "https":
            self.conn = http.client.HTTPSConnection(self.url.hostname, self.url.port or 443,
                timeout=limit, context=self.ssl_context)
        else:
            self.conn = http.client.HTTPConnection(self.url.hostname, self.url.port or 80, timeout=limit)
        self.connections_opened += 1

    def _arm(self, conn, deadline):
        """Set the socket limit for the next operation to min(idle, remaining budget)."""
        remaining = deadline - perf_counter()
        if remaining <= 0:
            raise _DeadlineExceeded()
        limit = min(self.idle_timeout, remaining)
        if conn.sock is not None:
            conn.sock.settimeout(limit)
        return limit

    def request(self):
        start = perf_counter()
        deadline = start + self.timeout
        row = dict(status=None, bytes=0, first_body_ms=None, error=None, connection=None)
        reused = self.strategy == "keepalive" and self.conn is not None
        try:
            limit = min(self.idle_timeout, deadline - perf_counter())
            if limit <= 0:
                raise _DeadlineExceeded()
            if self.conn is None:
                self._new_connection(limit)
                reused = False
            else:
                self.connections_reused += 1
            conn = self.conn
            row["connection"] = "reuse" if reused else "new"
            if conn.sock is not None:
                conn.sock.settimeout(limit)
            header_connection = "keep-alive" if self.strategy == "keepalive" else "close"
            headers = {**self.headers, "Connection": header_connection, "Accept-Encoding": "identity"}
            target = self.url.path + (("?" + self.url.query) if self.url.query else "")
            conn.request(self.method, target, body=self.body, headers=headers)
            self._arm(conn, deadline)
            r = conn.getresponse()
            will_close = r.will_close
            with r:
                row["status"] = r.status
                digest = hashlib.sha256()
                self._arm(conn, deadline)
                piece = r.read1(1)
                if perf_counter() >= deadline:
                    raise _DeadlineExceeded()
                if piece:
                    row["first_body_ms"] = round(1000 * (perf_counter() - start), 3)
                while piece:
                    digest.update(piece)
                    row["bytes"] += len(piece)
                    if row["bytes"] > 8 * 1024 * 1024:
                        raise ValueError("body too large")
                    self._arm(conn, deadline)
                    piece = r.read1(16384)
                if perf_counter() >= deadline:
                    raise _DeadlineExceeded()
                row["sha256"] = digest.hexdigest()
                if r.status != 200:
                    row["error"] = f"http_{r.status}"
                elif r.length or not row["bytes"]:
                    row["error"] = "incomplete"
                elif self.expected and row["sha256"] != self.expected:
                    row["error"] = "wrong_content"
            if will_close:
                self.close()
        except _DeadlineExceeded:
            row["error"] = "deadline"
            self.close()
        except TimeoutError:
            row["error"] = "deadline" if perf_counter() >= deadline - 0.002 else "idle_timeout"
            self.close()
        except (OSError, ValueError, http.client.HTTPException) as exc:
            row["error"] = type(exc).__name__
            self.close()
        finally:
            row["total_ms"] = round(1000 * (perf_counter() - start), 3)
            if self.strategy == "close":
                self.close()
        return row


def request(url, timeout, expected=None, *, idle_timeout=None, strategy="close"):
    """Backward-compatible one-shot wrapper around Client."""
    client = Client(url, timeout, expected, idle_timeout=idle_timeout, strategy=strategy)
    try:
        return client.request()
    finally:
        client.close()


def summary(rows, strategy=None):
    good = [r for r in rows if not r.get("error")]
    timeout_errors = ("idle_timeout", "deadline")
    if strategy is None:
        strategy = "keepalive" if any(r.get("connection") == "reuse" for r in rows) else "close"
    errors = Counter(r.get("error") for r in rows if r.get("error"))
    result = dict(
        requests=len(rows),
        success=len(good),
        failed=len(rows) - len(good),
        timeouts=sum(r.get("error") in timeout_errors for r in rows),
        deadlines=sum(r.get("error") == "deadline" for r in rows),
        idle_timeouts=sum(r.get("error") == "idle_timeout" for r in rows),
        connection_strategy=strategy,
        connections_opened=sum(r.get("connection") == "new" for r in rows),
        connections_reused=sum(r.get("connection") == "reuse" for r in rows),
        errors=dict(sorted(errors.items())),
    )
    for metric in ("first_body_ms", "total_ms"):
        values = sorted(r[metric] for r in good if r.get(metric) is not None)
        counts = {
            ("p%d" % q): (values[math.ceil(q * len(values) / 100.0) - 1] if values else None)
            for q in range(1, 101)
        }
        counts["max"] = counts["p100"]
        result[metric] = counts
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("url", help="http(s)://<private IPv4>[:port]/path")
    p.add_argument("--output", required=True, type=Path)
    p.add_argument("--clients", type=int, choices=range(1, 9), default=1)
    p.add_argument("--count", type=int, default=100)
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--timeout", type=float, default=4,
                   help="end-to-end deadline in seconds (default: 4)")
    p.add_argument("--idle-timeout", type=float, default=None,
                   help="single socket I/O idle timeout in seconds (default: --timeout)")
    p.add_argument("--connection", choices=("close", "keepalive"), default="close",
                   help="connection strategy: one connection per request or reused keep-alive (default: close)")
    p.add_argument("--expected", type=Path, help="reference file for byte-exact comparison")
    p.add_argument("--cookie-env", default="ESP_BENCH_COOKIE",
                   help="read Cookie from this environment variable; never saved in reports")
    p.add_argument("--ca", type=Path, help="CA file for the local HTTPS portal; verification stays enabled")
    p.add_argument("--echo-bytes", type=int, help="POST a deterministic payload to /api/echo and check every response")
    args = p.parse_args()
    url = urlsplit(args.url)
    try:
        host = ipaddress.IPv4Address(url.hostname)
        port = url.port
    except ValueError:
        p.error("use a private IPv4 address or loopback")
    if (url.scheme not in ("http", "https") or not url.path or url.username is not None or url.fragment
            or not any(host in ipaddress.ip_network(net) for net in
                       ["127.0.0.0/8", "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"])
            or port == 0 or not 1 <= args.count <= 1000 or not 1 <= args.rounds <= 10
            or not 0 < args.timeout <= 60
            or (args.idle_timeout is not None and not 0 < args.idle_timeout <= 60)):
        p.error("invalid endpoint or workload")
    headers = {}
    cookie = os.environ.get(args.cookie_env, "")
    if cookie:
        if len(cookie) > 767 or any(ord(c) < 32 or ord(c) > 126 for c in cookie):
            p.error("invalid Cookie environment variable")
        headers["Cookie"] = cookie
    context = ssl.create_default_context(cafile=str(args.ca) if args.ca else None) if url.scheme == "https" else None
    body, method = None, "GET"
    expected = hashlib.sha256(args.expected.read_bytes()).hexdigest() if args.expected else None
    if args.echo_bytes is not None:
        if url.path != "/api/echo" or not 1 <= args.echo_bytes <= 65536 or args.expected:
            p.error("--echo-bytes requires /api/echo, 1..65536 bytes, and no --expected")
        body = bytes((i * 31 + 17) & 255 for i in range(args.echo_bytes))
        method = "POST"
        expected = hashlib.sha256(body).hexdigest()
        headers["Content-Type"] = "application/octet-stream"
        headers["Origin"] = url.scheme + "://" + url.netloc
    local = threading.local()
    clients = []
    clients_lock = threading.Lock()

    def sample(_):
        client = getattr(local, "client", None)
        if client is None:
            client = Client(url, args.timeout, expected, idle_timeout=args.idle_timeout,
                            strategy=args.connection, headers=headers, method=method, body=body, ssl_context=context)
            local.client = client
            with clients_lock:
                clients.append(client)
        return client.request()

    failed = 0
    with args.output.open("x", encoding="utf8") as out:
        def log(record):
            print(json.dumps(record), file=out, flush=True)
        log(dict(url=args.url, clients=args.clients, timeout=args.timeout,
                 idle_timeout=args.idle_timeout, connection=args.connection, expected=expected,
                 method=method, echo_bytes=args.echo_bytes, authenticated=bool(cookie),
                 tls_verified=url.scheme=="https"))
        try:
            with ThreadPoolExecutor(args.clients) as pool:
                log(dict(warmup=sample(0)))
                local.client.close()  # warmup must not consume a ninth server socket
                for run in range(1, args.rounds + 1):
                    rows = []
                    round_start = perf_counter()
                    for i, row in enumerate(pool.map(sample, range(args.count))):
                        log(dict(run=run, sample=i + 1, **row))
                        rows.append(row)
                    report = dict(run=run, **summary(rows, strategy=args.connection))
                    report["elapsed_s"] = round(perf_counter() - round_start, 6)
                    report["body_mbps"] = round(sum(r["bytes"] for r in rows if not r.get("error")) * 8 /
                        max(report["elapsed_s"], 0.000001) / 1e6, 3)
                    failed += report["failed"]
                    log(report)
                    print(json.dumps(report), flush=True)
        finally:
            for client in clients:
                client.close()
    return int(failed != 0)


if __name__ == "__main__":
    raise SystemExit(main())
