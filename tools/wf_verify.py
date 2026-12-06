# -*- coding: utf-8 -*-
"""Read the workflow's run record and the page its run published.

Deliberately few requests: the board has sixteen lwIP sockets and a probe that
retries hard will exhaust them, which then looks exactly like a wedged board.
"""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"


def call(method, path, body=None, cookie=None):
    for _ in range(3):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=25)
            h = {"Content-Type": "application/json"}
            if cookie:
                h["Cookie"] = cookie
            c.request(method, path, body=body, headers=h)
            r = c.getresponse()
            data = r.read().decode("utf-8", "replace")
            sc = r.getheader("Set-Cookie") or ""
            c.close()
            return r.status, data, sc
        except Exception:  # noqa: BLE001
            time.sleep(2)
    return 0, "ERR", ""


st, body, sc = call(
    "POST", "/api/login", json.dumps({"user": "admin", "pass": "iflytek2026"})
)
if st != 200:
    print("login", st, body[:120])
    sys.exit(1)
cookie = sc.split(";")[0]

st, body, _ = call("GET", "/api/workflows", cookie=cookie)
print("list", st)
try:
    d = json.loads(body)
    for it in d.get("items", []):
        print("  %s trigger=%s next=%s last=%s fails=%s" % (
            it.get("name"), it.get("trigger"), it.get("nextText"), it.get("last"),
            it.get("fails")))
        for r in it.get("runs", []):
            print("    run at=%s ok=%s bytes=%s why=%s" % (
                r.get("at"), r.get("ok"), r.get("bytes"), r.get("why")))
except Exception as e:  # noqa: BLE001
    print("  parse", e, body[:200])

st, body, _ = call("GET", "/p/wf-daily-mem", cookie=cookie)
print("page", st, "bytes", len(body))
if st == 200:
    i = body.find("<pre>")
    j = body.find("</pre>", i)
    print("  answer:", body[i + 5:j].strip()[:220].replace("\n", " "))
else:
    print("  ", body[:160])
