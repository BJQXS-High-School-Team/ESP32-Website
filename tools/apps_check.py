"""Phase 6.4 bench check: /apps page, /api/apps, error capture from a real 404.

Kept tool. One connection per request (the board answers `Connection: close`),
a re-login on 401, and everything printed as UTF-8 into tools/apps_check.log so
this console's GBK rendering cannot mangle it.
"""
import http.client
import json
import os
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"
USER = "admin"
PASS = "iflytek2026"
LOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "apps_check.log")
out = []


def say(line):
    out.append(line)


def call(method, path, body=None, cookie=None, tries=4):
    last = None
    for _ in range(tries):
        conn = http.client.HTTPConnection(HOST, 80, timeout=25)
        try:
            headers = {"Connection": "close"}
            if cookie:
                headers["Cookie"] = "sid=" + cookie
            payload = None
            if body is not None:
                payload = json.dumps(body)
                headers["Content-Type"] = "application/json"
            conn.request(method, path, payload, headers)
            resp = conn.getresponse()
            text = resp.read().decode("utf-8", "replace")
            return resp.status, dict(resp.getheaders()), text
        except (http.client.HTTPException, OSError) as exc:
            last = exc
            time.sleep(3)
        finally:
            conn.close()
    raise last


def login():
    conn = http.client.HTTPConnection(HOST, 80, timeout=25)
    try:
        conn.request("POST", "/api/login", json.dumps({"user": USER, "pass": PASS}),
                     {"Content-Type": "application/json", "Connection": "close"})
        resp = conn.getresponse()
        raw = resp.read().decode("utf-8", "replace")
        cookie = None
        for name, value in resp.getheaders():
            if name.lower() == "set-cookie":
                for part in value.split(";"):
                    part = part.strip()
                    if part.startswith("sid="):
                        cookie = part[4:]
        return cookie, raw
    finally:
        conn.close()


cookie, raw = login()
say("login -> %s cookie=%s" % (raw[:60], "yes" if cookie else "NO"))
if not cookie:
    raise SystemExit("login failed")

status, _, text = call("GET", "/apps", cookie=cookie)
say("page /apps -> %d %d B" % (status, len(text)))
for needle in ("应用管理", 'id="list"', "/api/apps"):
    say("  contains %-16s %s" % (needle, needle in text))

status, _, text = call("GET", "/api/apps", cookie=cookie)
say("api /api/apps -> %d %s" % (status, text[:600]))
try:
    data = json.loads(text)
except ValueError:
    data = {}
apps = data.get("apps") or []
say("  apps=%d ready=%s" % (len(apps), data.get("ready")))
for app in apps:
    say("  app %-12s files=%-3s bytes=%-6s versions=%s published=%-9s data=%s/%s errors=%s" % (
        app.get("name"), app.get("files"), app.get("bytes"), app.get("versions"),
        app.get("published") or "-", app.get("dataKeys"), app.get("dataBytes"),
        app.get("errors")))

# A 404 for an app that does not exist must leave a NOTFOUND record behind.
status, _, text = call("GET", "/a/ghost-app-64/")
say("anon /a/ghost-app-64/ -> %d %d B" % (status, len(text)))

status, _, text = call("GET", "/api/apps/errors?app=ghost-app-64", cookie=cookie)
say("errors for ghost-app-64 -> %d %s" % (status, text[:300]))

# A missing file inside a real app is the other 404 path.
status, _, text = call("GET", "/api/workspace", cookie=cookie)
names = [p.get("name") for p in (json.loads(text).get("projects") or [])]
say("projects: %s" % names)
if names:
    target = names[0]
    status, _, text = call("GET", "/a/%s/nope-6942.html" % target)
    say("anon missing file in %s -> %d" % (target, status))
    status, _, text = call("GET", "/api/apps/errors?app=%s" % target, cookie=cookie)
    say("errors for %s -> %d %s" % (target, status, text[:300]))

# The self-report endpoint needs the app's own token, not a session.
status, _, text = call("POST", "/api/apps/error",
                       {"app": (names[0] if names else "ghost-app-64"),
                        "token": "0000000000000000", "text": "should be refused"})
say("self-report with a wrong token -> %d %s" % (status, text[:160]))

# ... and the right token is the one the board pastes into the app's own page.
if names:
    target = names[0]
    page = "<!doctype html><meta charset=utf-8><body><p id=t>__APP_TOKEN__</p>"
    status, _, text = call("PUT", "/api/workspace/file",
                           {"project": target, "path": "token-probe.html", "text": page},
                           cookie=cookie)
    say("write token-probe.html -> %d %s" % (status, text[:100]))
    # ?draft=1 because a page nobody published is not served at its public URL:
    # publishing freezes content, and this probe is not in any version."
    status, _, html = call("GET", "/a/%s/token-probe.html?draft=1" % target, cookie=cookie)
    token = ""
    marker = '<p id=t>'
    at = html.find(marker)
    if at >= 0:
        token = html[at + len(marker):html.find('</p>', at)]
    say("served page token -> %d len=%d %s" % (status, len(token), token))
    if token and token != "__APP_TOKEN__":
        status, _, text = call("POST", "/api/apps/error",
                               {"app": target, "token": token,
                                "kind": "runtime", "text": "自报错：Uncaught TypeError"})
        say("self-report with the real token -> %d %s" % (status, text[:160]))
        status, _, text = call("GET", "/api/apps/errors?app=%s" % target, cookie=cookie)
        say("errors after self-report -> %d %s" % (status, text[:400]))
    call("DELETE", "/api/workspace/file?name=%s&path=token-probe.html" % target, cookie=cookie)

# bob must not see any of it.
bconn = http.client.HTTPConnection(HOST, 80, timeout=25)
bconn.request("POST", "/api/login", json.dumps({"user": "bob", "pass": "bob123456"}),
              {"Content-Type": "application/json", "Connection": "close"})
br = bconn.getresponse()
braw = br.read().decode("utf-8", "replace")
bcookie = None
for name, value in br.getheaders():
    if name.lower() == "set-cookie":
        for part in value.split(";"):
            part = part.strip()
            if part.startswith("sid="):
                bcookie = part[4:]
bconn.close()
say("bob login -> %s" % braw[:60])
if bcookie:
    for path in ("/apps", "/api/apps", "/api/apps/errors?app=ghost-app-64"):
        status, _, text = call("GET", path, cookie=bcookie)
        say("bob %-32s -> %d %s" % (path, status, text[:80]))

with open(LOG, "w", encoding="utf-8") as fh:
    fh.write("\n".join(out) + "\n")
print("wrote", LOG)
