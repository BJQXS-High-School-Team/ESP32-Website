# -*- coding: utf-8 -*-
"""Walk an exported bundle: does the header's byte accounting match the bodies?"""
import http.client
import json
import sys

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"


def login():
    c = http.client.HTTPConnection(HOST, 80, timeout=30)
    c.request("POST", "/api/login", body=json.dumps({"user": "admin", "pass": "iflytek2026"}),
              headers={"Content-Type": "application/json"})
    r = c.getresponse()
    r.read()
    cookie = (r.getheader("Set-Cookie") or "").split(";")[0]
    c.close()
    return cookie


cookie = login()
c = http.client.HTTPConnection(HOST, 80, timeout=40)
c.request("GET", "/api/sync/export", headers={"Cookie": cookie})
r = c.getresponse()
raw = r.read()
c.close()

marker = b"#BODIES\n"
idx = raw.find(marker)
print("bundle bytes", len(raw), "marker at", idx)
head = raw[:idx].decode("utf-8", "replace")
body = raw[idx + len(marker):]
print("body bytes", len(body))

recs = [ln for ln in head.split("\n") if ln.startswith("R|")]
pos = 0
drift = None
for i, ln in enumerate(recs):
    f = ln.split("|")
    key, nbytes = f[1], int(f[7])
    if pos + nbytes > len(body):
        print("  record %d (%s) claims %d but only %d left" % (i, key, nbytes, len(body) - pos))
        drift = i
        break
    pos += nbytes
print("claimed total", pos, "actual", len(body), "leftover", len(body) - pos)
if len(body) - pos != 0:
    print("MISMATCH at record", drift if drift is not None else len(recs))
    # 说过 MISMATCH 就得让调用者知道：以前这里打完一行照样 exit 0，
    # 任何拿退出码当判据的封装都会把它当成通过（2026-12-09 统一过一遍）。
    sys.exit(1)
