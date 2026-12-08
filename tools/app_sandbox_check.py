#!/usr/bin/env python3
"""Does a workspace app really run in a box, measured in a real browser?

``/a/<project>/<page>`` serves model-written code from the same host as the
portal. If that page ran with the visitor's origin, one bad line could read the
session and POST on their behalf. The board answers that with a CSP
``sandbox`` header: the document gets an opaque origin, so its own script still
runs but ``document.cookie``, ``localStorage`` and cookie-bearing
``fetch('/api/...')`` no longer reach this board (``src/PortalRoutes.cpp:789``).

That is the claim. This checks it where it can only be checked - in Chrome -
with a real session cookie already in the browser:

  1. log in, write a probe page into a scratch project, fetch it over HTTP and
     read the header that goes out;
  2. open it in headless Chrome and ask the page itself what it can see.

The decisive check is #11: the browser holds a valid ``sid``, the probe does
``fetch('/api/status')``, and the answer has to be 401. Without the sandbox the
same line returns 200 with the visitor's data. Everything else (script ran,
localStorage refused, no cookies) supports it.

    python -X utf8 tools/app_sandbox_check.py [--board 192.168.1.53]

Needs Google Chrome (same requirement as ``pages_browser_check.py``) and the
``websockets`` package. Cleans up its own project; a leftover ``sbxprobe``
project only means an earlier run died before the last step.
"""

import argparse
import asyncio
import http.client
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import websockets  # noqa: E402

import pages_browser_check as pbc  # noqa: E402

USER = ("admin", "iflytek2026")
PROJECT = "sbxprobe"
PAGE = "probe.html"

# The probe reports what it can reach. Nothing here is secret: every value is
# either a fact about the document (did my script run?) or a refusal.
PROBE_HTML = """<!doctype html><meta charset=utf-8><title>sandbox probe</title>
<body style="font:16px system-ui;padding:1rem">
<p id="ran">booting</p>
<script>
  document.getElementById('ran').textContent = 'script ran';
  try { localStorage.setItem('probe', '1'); window.__ls = 'writable'; }
  catch (e) { window.__ls = 'refused:' + String((e && e.name) || e); }
  // Reading document.cookie in an opaque origin throws, so this needs its own
  // guard: an uncaught throw here would abort the rest of the probe.
  try { window.__cookie = String(document.cookie || ''); }
  catch (e) { window.__cookie = 'refused:' + String((e && e.name) || e); }
  // location.origin is the URL's origin, not the document's: in a sandboxed
  // document it still reads http://<board>, which looks reassuring and means
  // nothing. self.origin is the one that reports "null" for an opaque origin.
  window.__origin = String(self.origin || 'none');
</script>
</body>
"""


def say(line):
    print(line, flush=True)


def call(board, method, path, body=None, cookie=None, timeout=40):
    conn = http.client.HTTPConnection(board, 80, timeout=timeout)
    headers = {"Connection": "close"}
    payload = None
    if body is not None:
        payload = json.dumps(body, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json; charset=utf-8"
    if cookie:
        headers["Cookie"] = "sid=" + cookie
    conn.request(method, path, payload, headers)
    res = conn.getresponse()
    raw = res.read().decode("utf-8", "replace")
    head = dict((k.lower(), v) for k, v in res.getheaders())
    conn.close()
    return res.status, head, raw


def login(board, user, password):
    status, head, raw = call(board, "POST", "/api/login", {"user": user, "pass": password})
    cookie = None
    for part in (head.get("set-cookie") or "").split(";"):
        part = part.strip()
        if part.startswith("sid="):
            cookie = part[4:]
    return status, cookie, raw


async def browser_checks(board, user, password, failures):
    """Open the probe with a live session in the browser and ask it questions."""
    checks = 0
    port = pbc.free_port()
    profile = pathlib.Path(tempfile.mkdtemp(prefix="dsh-chrome-sbx-"))
    chrome = pbc.start_chrome(port, profile)
    try:
        pbc.wait_for_devtools(port)
        target = pbc.new_target(port)
        async with websockets.connect(target["webSocketDebuggerUrl"], max_size=1 << 24) as ws:
            dev = pbc.DevTools(ws)
            for method in ("Page.enable", "Runtime.enable", "Log.enable", "Network.enable"):
                await dev.call(method)
            await dev.call(
                "Page.addScriptToEvaluateOnNewDocument",
                source=(
                    "window.__errs=[];"
                    "addEventListener('error',function(e){"
                    "window.__errs.push(String((e&&e.message)||e));});"
                    "addEventListener('unhandledrejection',function(e){"
                    "window.__errs.push('rejection: '+String(e&&e.reason));});"
                ),
            )

            base = "http://%s" % board

            async def js(expr, await_promise=False):
                res = await dev.call(
                    "Runtime.evaluate", expression=expr, returnByValue=True,
                    awaitPromise=await_promise,
                )
                if res.get("exceptionDetails"):
                    raise RuntimeError(str(res["exceptionDetails"])[:200])
                return res.get("result", {}).get("value")

            # A session has to be in the browser for check #11 to mean anything.
            await dev.call("Page.navigate", url=base + "/login")
            await dev.drain(1.0)
            creds = json.dumps({"user": user, "pass": password})
            status = await js(
                "(async () => {"
                "  const r = await fetch('/api/login', {method:'POST',"
                "    headers:{'Content-Type':'application/json'}, body: %s});"
                "  return r.status;"
                "})()" % json.dumps(creds),
                await_promise=True,
            )
            checks += 1
            if status != 200:
                failures.append("browser login -> %r" % (status,))
                say("FAIL the browser could not log in (%r)" % (status,))
                return checks

            # Same browser, valid cookie, now the app page.
            await dev.call("Page.navigate", url="%s/a/%s/%s?draft=1" % (base, PROJECT, PAGE))
            await dev.drain(2.0)
            events = await dev.drain(0.4)

            got = await js(
                "(() => ({ran: (document.getElementById('ran')||{}).textContent || '',"
                " ls: window.__ls || '', cookie: window.__cookie,"
                " origin: window.__origin || '',"
                " nodes: document.querySelectorAll('*').length}))()"
            )
            want = [
                # 7: the document rendered at all
                ("the app page rendered", got.get("nodes", 0) >= 3, "%r elements" % got.get("nodes")),
                # 8: its own script still runs - the sandbox is not a no-script box
                ("the app's own script ran", got.get("ran") == "script ran", "text %r" % got.get("ran")),
                # 9: opaque origin means no browser storage
                ("localStorage is refused",
                 str(got.get("ls", "")).startswith("refused"), "got %r" % got.get("ls")),
                # 10: and no cookies are readable (reading them throws, which is
                # the answer we want - "refused:SecurityError", not "")
                ("document.cookie is refused",
                 str(got.get("cookie", "")).startswith("refused"), "got %r" % got.get("cookie")),
                # 11: opaque origin means same-origin reads are never authenticated
                ("the document has an opaque origin", got.get("origin") == "null",
                 "origin %r" % got.get("origin")),
            ]
            for name, ok, detail in want:
                checks += 1
                if not ok:
                    failures.append(name)
                    say("FAIL %s (%s)" % (name, detail))

            # From an opaque origin this either fails outright (CORS: the board
            # sends no Access-Control-Allow-Origin) or comes back 401 because no
            # cookie was attached. Either is the point; 200 would be the bug.
            reach = await js(
                "(async () => {"
                "  try { const r = await fetch('/api/status', {credentials:'same-origin'});"
                "        return 'status:' + r.status; }"
                "  catch (e) { return 'blocked:' + String((e && e.message) || e); }"
                "})()",
                await_promise=True,
            )
            checks += 1
            if reach == "status:200":
                failures.append("the sandboxed page read /api/status as the visitor")
                say("FAIL the sandboxed page read /api/status as the visitor")
            elif reach != "status:401" and not str(reach).startswith("blocked:"):
                failures.append("sandboxed fetch('/api/status') -> %r" % (reach,))
                say("FAIL sandboxed fetch('/api/status') -> %r" % (reach,))
            else:
                say("ok   sandboxed fetch('/api/status') -> %s" % str(reach)[:90])

            errs = await js("(window.__errs || []).slice(0, 3)") or []
            checks += 1
            if errs:
                failures.append("page errors: %s" % "; ".join(str(e)[:120] for e in errs))
                say("FAIL the probe page threw: %s" % "; ".join(str(e)[:120] for e in errs))

            checks += 1
            noise = [(kind, text) for kind, text in pbc.bad_events(events)]
            if noise:
                failures.append("console: %s" % "; ".join("%s %s" % (k, t[:100]) for k, t in noise))
                say("FAIL console during the app page: %s" % "; ".join("%s %s" % (k, t[:100]) for k, t in noise))

            for name, ok, detail in want:
                if ok:
                    say("ok   %-34s %s" % (name, detail))
    finally:
        chrome.terminate()
        try:
            chrome.wait(timeout=10)
        except Exception:
            chrome.kill()
    return checks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", default="192.168.1.53")
    args = ap.parse_args()

    checks = 0
    failures = []

    status, cookie, raw = login(args.board, *USER)
    checks += 1
    if status != 200 or not cookie:
        say("FAIL login -> %r %s" % (status, raw[:120]))
        return 1
    say("ok   admin session (%d)" % status)

    # A scratch project, so nothing of the operator's gets touched. A leftover
    # one from an interrupted run is fine: the next step overwrites the page.
    status, _, raw = call(args.board, "POST", "/api/workspace", {"name": PROJECT}, cookie)
    say("project %s -> %d %s" % (PROJECT, status, raw[:120]))
    already = status == 400 and ("已存在" in raw or "exists" in raw)
    if status != 200 and not already:
        failures.append("create project -> %r %s" % (status, raw[:120]))
        return 1

    status, _, raw = call(
        args.board, "PUT", "/api/workspace/file",
        {"project": PROJECT, "path": PAGE, "text": PROBE_HTML}, cookie,
    )
    checks += 1
    if status != 200:
        say("FAIL write %s -> %r %s" % (PAGE, status, raw[:160]))
        return 1
    say("ok   probe page written (%d)" % status)

    url = "/a/%s/%s?draft=1" % (PROJECT, PAGE)
    status, head, html = call(args.board, "GET", url)
    checks += 1
    if status != 200 or "script ran" not in html and "booting" not in html:
        say("FAIL GET %s -> %r %r" % (url, status, html[:160]))
        return 1
    csp = head.get("content-security-policy", "")
    checks += 1
    if "sandbox" not in csp:
        failures.append("the app page has no sandbox CSP (got %r)" % (csp,))
        say("FAIL the app page has no sandbox CSP (got %r)" % (csp,))
    else:
        say("ok   the app page carries CSP %r" % csp[:90])
    checks += 1
    # allow-same-origin next to allow-scripts would hand the sandbox back its
    # origin, and with it the visitor's session. That word must not be there.
    if "allow-same-origin" in csp:
        failures.append("the sandbox grants allow-same-origin, which cancels it")
        say("FAIL the sandbox grants allow-same-origin, which cancels it")
    else:
        say("ok   no allow-same-origin (that word would cancel the box)")

    checks += asyncio.run(browser_checks(args.board, *USER, failures))

    # Leave nothing behind: a scratch project would occupy one of the four slots
    # and the next run of anything that creates projects would trip over it.
    # Log in again first: the board keeps one session per user, and the browser
    # login in the step above replaced ours (that is what 401 need_login means).
    status, cookie, _ = login(args.board, *USER)
    if status != 200 or not cookie:
        failures.append("cleanup: could not log back in (%r)" % (status,))
    status, _, raw = call(args.board, "DELETE", "/api/workspace?name=" + PROJECT, None, cookie)
    checks += 1
    if status != 200:
        failures.append("cleanup: deleting %s -> %r %s" % (PROJECT, status, raw[:120]))
        say("FAIL cleanup: deleting %s -> %r %s" % (PROJECT, status, raw[:120]))
    else:
        say("ok   scratch project removed (%d)" % status)

    print()
    if failures:
        say("APP SANDBOX FAILED (%d check(s) ran, %d problem(s)):" % (checks, len(failures)))
        for item in failures:
            say("  - " + item)
        return 1
    say("APP SANDBOX OK (%d checks)" % checks)
    return 0


if __name__ == "__main__":
    sys.exit(main())
