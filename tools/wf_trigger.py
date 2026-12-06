# -*- coding: utf-8 -*-
"""Trigger one workflow run right now, so a serial capture can watch it.

One connection per request: the portal answers Connection: close, and lwIP parks
closed sockets in TIME_WAIT - reusing a connection looks like a dead board.
"""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"
NAME = sys.argv[2] if len(sys.argv) > 2 else "daily-mem"


def call(method, path, body=None, cookie=None, tries=4):
    last = None
    for _ in range(tries):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=20)
            h = {"Content-Type": "application/json"}
            if cookie:
                h["Cookie"] = cookie
            c.request(method, path, body=body, headers=h)
            r = c.getresponse()
            data = r.read().decode("utf-8", "replace")
            sc = r.getheader("Set-Cookie") or ""
            c.close()
            return r.status, data, sc
        except Exception as e:  # noqa: BLE001
            last = e
            time.sleep(1)
    return 0, "ERR %r" % (last,), ""


st, body, sc = call(
    "POST", "/api/login", json.dumps({"user": "admin", "pass": "iflytek2026"})
)
if st != 200:
    print("login", st, body[:120])
    sys.exit(1)
cookie = sc.split(";")[0]
print("login ok")

st, body, _ = call(
    "POST",
    "/api/workflows/run",
    json.dumps({"name": NAME}),
    cookie=cookie,
)
print("run", st, body[:200])
