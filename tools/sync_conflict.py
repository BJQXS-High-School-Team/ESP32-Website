# -*- coding: utf-8 -*-
"""Phase 6.2b proof, in one go: snapshot -> edit local -> import old bundle ->
conflict archived (and now visible as a count) -> re-import is idempotent."""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"
CONN = None


def connect():
    global CONN
    if CONN is None:
        CONN = http.client.HTTPConnection(HOST, 80, timeout=40)
    return CONN


def req(method, path, body=None, raw=None, ctype="application/json", cookie=None, tries=3):
    for attempt in range(tries):
        try:
            c = connect()
            headers = {}
            payload = None
            if raw is not None:
                payload = raw
                headers["Content-Type"] = ctype
            elif body is not None:
                payload = json.dumps(body, ensure_ascii=False).encode("utf-8")
                headers["Content-Type"] = "application/json"
            if cookie:
                headers["Cookie"] = cookie
            c.request(method, path, body=payload, headers=headers)
            r = c.getresponse()
            data = r.read()
            return r.status, data
        except (http.client.HTTPException, OSError):
            try:
                CONN.close()
            except Exception:
                pass
            globals()["CONN"] = None
            if attempt == tries - 1:
                raise
            time.sleep(3)


def login():
    c = http.client.HTTPConnection(HOST, 80, timeout=30)
    c.request("POST", "/api/login", body=json.dumps({"user": "admin", "pass": "iflytek2026"}),
              headers={"Content-Type": "application/json"})
    r = c.getresponse()
    r.read()
    cookie = (r.getheader("Set-Cookie") or "").split(";")[0]
    c.close()
    return cookie


def txt(data):
    return data.decode("utf-8", "replace")


def js(data):
    try:
        return json.loads(txt(data))
    except ValueError:
        return {"_raw": txt(data)[:160]}


cookie = login()
print("login", bool(cookie))

st, data = req("GET", "/api/sync", cookie=cookie)
before = js(data)
print("status before", txt(data)[:220])

st, bundle = req("GET", "/api/sync/export", cookie=cookie)
print("export", st, len(bundle), "bytes")
kbi = [ln for ln in txt(bundle).split("\n") if ln.startswith("R|kbi")]
print("  kbi record:", kbi[0] if kbi else "(none)")

# edit a local syncable object
st, data = req("PUT", "/api/kb", body={"title": "冲突测试", "text": "冲突测试正文 SDIO 时钟",
                                       "id": "conf%02d" % (int(time.time()) % 100)}, cookie=cookie)
print("kb put", st, txt(data)[:80])

st, data = req("POST", "/api/sync/import", raw=bundle, ctype="text/plain; charset=utf-8",
               cookie=cookie)
first = js(data)
print("import #1", st, txt(data)[:200])

st, data = req("GET", "/api/sync", cookie=cookie)
after = js(data)
print("status after", txt(data)[:240])
print("  conflicts before", before.get("conflicts"), "-> after", after.get("conflicts"))
print("  queued before", before.get("queued"), "-> after", after.get("queued"))

st, data = req("POST", "/api/sync/import", raw=bundle, ctype="text/plain; charset=utf-8",
               cookie=cookie)
second = js(data)
print("import #2 (same bundle)", st, txt(data)[:200])

st, data = req("GET", "/api/sync/export", cookie=cookie)
print("export2", st, len(data), "bytes")

st, data = req("GET", "/api/sync", cookie="")
print("anonymous", st)
