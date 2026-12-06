# -*- coding: utf-8 -*-
"""Phase 6.2b: the two tombstone rules, proven on the real board.

A. an OLD bundle must not resurrect a locally deleted object (DELETE_REMOTE)
B. a NEWER copy of that same object must come back (PULL)
"""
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
            return r.status, r.read()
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


def txt(d):
    return d.decode("utf-8", "replace")


def js(d):
    try:
        return json.loads(txt(d))
    except ValueError:
        return {"_raw": txt(d)[:200]}


def records(bundle):
    head = txt(bundle).split("#BODIES\n", 1)[0]
    return [ln for ln in head.split("\n") if ln.startswith("R|")]


def find_rec(bundle, key):
    for ln in records(bundle):
        if ln.split("|")[1] == key:
            return ln
    return None


def bump_lm(bundle, key, when):
    out = []
    for line in txt(bundle).split("\n"):
        if line.startswith("R|" + key + "|"):
            f = line.split("|")
            f[5] = str(when)
            out.append("|".join(f))
        else:
            out.append(line)
    return "\n".join(out).encode("utf-8")


def kb_docs(cookie):
    st, data = req("GET", "/api/kb", cookie=cookie)
    return {d.get("id"): d.get("chunks") for d in js(data).get("docs", [])}


cookie = login()
docs = kb_docs(cookie)
print("kb docs:", docs)

st, bundle_a = req("GET", "/api/sync/export", cookie=cookie)
keys = [ln.split("|")[1] for ln in records(bundle_a)]
print("bundle A:", st, len(bundle_a), "bytes,", len(keys), "records")
print("  kbc keys:", [k for k in keys if k.startswith("kbc")])

chunk_key = None
victim = None
for doc_id in docs:
    cand = "kbc0" + doc_id + "00"
    if cand in keys:
        victim, chunk_key = doc_id, cand
        break
if chunk_key is None:
    print("no chunk record to test with - aborting")
    raise SystemExit(1)
print("victim:", victim, "chunk record:", chunk_key)
print("  before delete:", find_rec(bundle_a, chunk_key))

st, data = req("DELETE", "/api/kb?id=" + victim, cookie=cookie)
print("delete", st, txt(data)[:60], "-> docs", sorted(kb_docs(cookie)))

st, bundle_b = req("GET", "/api/sync/export", cookie=cookie)
print("  after delete :", find_rec(bundle_b, chunk_key))

print("--- A: old bundle must not resurrect it ---")
st, data = req("POST", "/api/sync/import", raw=bundle_a, ctype="text/plain; charset=utf-8",
               cookie=cookie)
print("import A", st, txt(data)[:160])
st, bundle_c = req("GET", "/api/sync/export", cookie=cookie)
print("  now          :", find_rec(bundle_c, chunk_key))

print("--- B: a newer copy must come back (PULL) ---")
future = int(time.time()) + 7200
newer = bump_lm(bundle_a, chunk_key, future)
print("  bumped lm to", future)
st, data = req("POST", "/api/sync/import", raw=newer, ctype="text/plain; charset=utf-8",
               cookie=cookie)
print("import B", st, txt(data)[:160])
st, bundle_d = req("GET", "/api/sync/export", cookie=cookie)
print("  after PULL   :", find_rec(bundle_d, chunk_key))

st, data = req("GET", "/api/sync", cookie=cookie)
print("status", txt(data)[:240])
