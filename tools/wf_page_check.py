# -*- coding: utf-8 -*-
"""Is /workflows there, and is it still an admin page?

Two accounts, two answers. bob is a normal account: he must get 403 on the page and
on the API, while the published result pages stay readable by anyone.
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
            code = r.status
            c.close()
            return code, data, sc
        except Exception:  # noqa: BLE001
            time.sleep(2)
    return 0, "ERR", ""


def login(user, pw):
    st, body, sc = call("POST", "/api/login", json.dumps({"user": user, "pass": pw}))
    return (sc.split(";")[0] if st == 200 else None), st


admin, st = login("admin", "iflytek2026")
print("admin login", st)
bob, st2 = login("bob", "bob123456")
print("bob login", st2)

st, body, _ = call("GET", "/workflows", cookie=admin)
print("admin /workflows", st, "bytes", len(body),
      "| has 工作流", "工作流" in body, "| has id=create", 'id="create"' in body,
      "| has /api/workflows", "/api/workflows" in body)

st, body, _ = call("GET", "/workflows", cookie=bob)
print("bob   /workflows", st, "(want 403)")

st, body, _ = call("GET", "/api/workflows", cookie=bob)
print("bob   /api/workflows", st, body[:80])

st, body, _ = call("GET", "/api/workflows", cookie=admin)
print("admin /api/workflows", st, "count",
      (json.loads(body).get("count") if st == 200 else "?"))

st, body, _ = call("GET", "/p/wf-daily-mem")
print("anon  /p/wf-daily-mem", st, "bytes", len(body))
