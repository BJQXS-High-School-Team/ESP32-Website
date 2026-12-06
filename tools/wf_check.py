# -*- coding: utf-8 -*-
"""Phase 6.3b bench check: create a workflow, run it now, read the page it wrote.

Two traps this script is built around:
  * the portal answers Connection: close, so one connection per request;
  * /p/<name> redirects 303 to /login without the session cookie, and the session
    itself expires mid-run, so every authenticated call re-logs in on 401.
"""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"
USER, PASS = "admin", "iflytek2026"
NAME = "daily-mem"
OUT = []
COOKIE = [""]


def say(*parts):
    OUT.append(" ".join(str(p) for p in parts))


def call(method, path, body=None, auth=False):
    data = None
    h = {}
    if auth and COOKIE[0]:
        h["Cookie"] = COOKIE[0]
    if body is not None:
        data = body.encode("utf-8") if isinstance(body, str) else body
        h["Content-Type"] = "application/json"
    last = None
    for _ in range(4):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=40)
            c.request(method, path, body=data, headers=h)
            r = c.getresponse()
            raw = r.read()
            status = r.status
            hdrs = dict(r.getheaders())
            c.close()
            return status, hdrs, raw
        except (http.client.HTTPException, OSError) as exc:
            last = exc
            time.sleep(2)
    raise SystemExit("request failed %s (%s)" % (path, last))


def login():
    c = http.client.HTTPConnection(HOST, 80, timeout=20)
    body = json.dumps({"user": USER, "pass": PASS})
    c.request("POST", "/api/login", body=body, headers={"Content-Type": "application/json"})
    r = c.getresponse()
    r.read()
    cookie = (r.getheader("Set-Cookie") or "").split(";")[0]
    c.close()
    COOKIE[0] = cookie
    return cookie


def auth_call(method, path, body=None):
    st, hdrs, raw = call(method, path, body, auth=True)
    if st == 401:
        login()
        st, hdrs, raw = call(method, path, body, auth=True)
    return st, hdrs, raw


def main():
    say("login", "ok" if login() else "FAILED")

    # Start from a known state: an old record keeps its old at/every fields, so a
    # recreate is the only way to see the numbers the new code actually stores.
    st, _, raw = call("DELETE", "/api/workflows?name=" + NAME, auth=True)
    say("clean", st, raw.decode("utf-8", "replace")[:120])

    payload = {
        "name": NAME,
        "title": "每日内存小结",
        "trigger": "daily",
        "at": 480,
        "prompt": "用一句话报告这块板子现在的可用堆和运行时间，不要调用工具。",
    }
    st, _, raw = auth_call("POST", "/api/workflows", json.dumps(payload, ensure_ascii=True))
    say("create", st, raw.decode("utf-8", "replace"))

    st, _, raw = auth_call("GET", "/api/workflows")
    try:
        board = json.loads(raw.decode("utf-8"))
    except Exception as exc:
        board = {"parse_error": str(exc), "raw": raw[:200].decode("utf-8", "replace")}
    say("list", st, json.dumps({k: v for k, v in board.items() if k != "items"},
                               ensure_ascii=False))
    for item in board.get("items", []):
        say("  item", item.get("name"), item.get("trigger"),
            "at=%s" % item.get("at"), "every=%s" % item.get("every"),
            "promptBytes=%s" % item.get("promptBytes"),
            "next=%s" % item.get("nextText"), "enabled=%s" % item.get("enabled"))

    st, _, raw = auth_call("POST", "/api/workflows/run", json.dumps({"name": NAME}))
    say("run", st, raw.decode("utf-8", "replace"))

    page_ok = False
    for i in range(24):
        time.sleep(5)
        st, _, raw = call("GET", "/p/wf-" + NAME, auth=True)
        body = raw.decode("utf-8", "replace")
        say("poll %2d" % i, st, len(body), "bytes")
        if st == 200 and "<pre>" in body:
            page_ok = True
            start = body.index("<pre>") + 5
            end = body.index("</pre>")
            say("  page text:", body[start:end][:300].replace("\n", " | "))
            break
        st2, _, raw2 = auth_call("GET", "/api/workflows")
        try:
            state = json.loads(raw2.decode("utf-8"))
        except Exception:
            state = {}
        for item in state.get("items", []):
            runs = item.get("runs") or []
            if runs:
                say("  last run:", json.dumps(runs[-1], ensure_ascii=False))

    say("PAGE OK" if page_ok else "PAGE MISSING")

    st, _, raw = auth_call("GET", "/api/status")
    try:
        st_json = json.loads(raw.decode("utf-8"))
        say("heap", json.dumps(st_json.get("heap"), ensure_ascii=False),
            "uptime", st_json.get("uptime"))
    except Exception:
        pass

    st, _, raw = auth_call("DELETE", "/api/workflows?name=" + NAME)
    say("delete", st, raw.decode("utf-8", "replace"))
    st, _, raw = auth_call("GET", "/api/workflows")
    say("after delete", st, raw[:160].decode("utf-8", "replace"))


main()
text = "\n".join(OUT) + "\n"
open("tools/wf_check.log", "w", encoding="utf-8").write(text)
print(text)
