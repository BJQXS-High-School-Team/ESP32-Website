#!/usr/bin/env python3
"""Does a workspace app really run in a box, measured in a real browser?

``/a/<project>/<page>`` serves model-written code from the same host as the
portal. If that page ran with the visitor's origin, one bad line could read the
session and POST on their behalf. The board answers that with a CSP
``sandbox`` header: the document gets an opaque origin, so its own script still
runs but ``document.cookie``, ``localStorage`` and cookie-bearing
``fetch('/api/...')`` no longer reach this board (``src/PortalRoutes.cpp:789``).

That is the claim. This checks it where it can only be checked - in Chrome -
with a real session cookie already in the browser, on both paths an app can be
served by:

  * the draft (``?draft=1``), which is what the studio preview shows, and
  * the published copy ``/a/<project>/``, which is what a stranger gets.

The published leg also checks that publishing freezes: editing the file after
the publish must not change what ``/a/<project>/`` serves.

The decisive check is the fetch: the browser holds a valid ``sid``, the probe
does ``fetch('/api/status')``, and the answer must not be 200. Without the
sandbox the same line returns the visitor's own data. Everything else (script
ran, localStorage refused, no readable cookies, opaque origin) supports it.

    python -X utf8 tools/app_sandbox_check.py [--board 192.168.1.63]

Needs Google Chrome (same requirement as ``pages_browser_check.py``) and the
``websockets`` package. Cleans up its own project *and* its `/apps` record; a
leftover ``sbxprobe`` project only means an earlier run died before the last
step. The record cleanup needs ``DELETE /api/apps`` — on a board flashed before
2026-12-09 that route answers 405, and the tool says so instead of pretending.

This replaces ``tools/sandbox_probe.py``, which published the same probe app but
only printed the CSP header: the page's script never ran, so it could not tell a
working sandbox from a broken one.
"""

import os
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
# The project's start page is ``root`` (``index.html`` by default), and
# ``/a/<project>/`` serves exactly that file - so the probe has to be the root
# page for the published leg to be a real visitor URL.
PAGE = "index.html"

# The probe reports what it can reach. Nothing here is secret: every value is
# either a fact about the document (did my script run? which copy am I?) or a
# refusal. ``build`` is the marker that tells the draft from the published copy.
PROBE_HTML = """<!doctype html><meta charset=utf-8><title>sandbox probe</title>
<body style="font:16px system-ui;padding:1rem">
<p id="build">%(mark)s</p>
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


def probe_html(mark):
    return PROBE_HTML % {"mark": mark}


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


async def browser_checks(board, user, password, failures, legs):
    """Open each app path with a live session in the browser and ask it questions.

    ``legs`` is a list of ``(label, path, expected_build)``. One Chrome, one
    login, one navigation per leg - so the session cookie is present for both,
    which is the interesting state: the box has to hold even for a logged-in
    visitor.
    """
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

            # A session has to be in the browser for the fetch check to mean
            # anything: without it a 401 would prove nothing.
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

            for label, path, want_build in legs:
                await dev.call("Page.navigate", url=base + path)
                await dev.drain(2.0)
                events = await dev.drain(0.4)

                got = await js(
                    "(() => ({ran: (document.getElementById('ran')||{}).textContent || '',"
                    " build: (document.getElementById('build')||{}).textContent || '',"
                    " ls: window.__ls || '', cookie: window.__cookie,"
                    " origin: window.__origin || '',"
                    " nodes: document.querySelectorAll('*').length}))()"
                )
                want = [
                    # the document rendered at all
                    ("%s: the app page rendered" % label, got.get("nodes", 0) >= 3,
                     "%r elements" % got.get("nodes")),
                    # its own script still runs - the sandbox is not a no-script box
                    ("%s: the app's own script ran" % label,
                     got.get("ran") == "script ran", "text %r" % got.get("ran")),
                    # which copy is this: the published page must be the frozen one
                    ("%s: serving the %s copy" % (label, want_build),
                     got.get("build") == want_build, "marker %r" % got.get("build")),
                    # opaque origin means no browser storage
                    ("%s: localStorage is refused" % label,
                     str(got.get("ls", "")).startswith("refused"), "got %r" % got.get("ls")),
                    # and no cookies are readable (reading them throws, which is
                    # the answer we want - "refused:SecurityError", not "")
                    ("%s: document.cookie is refused" % label,
                     str(got.get("cookie", "")).startswith("refused"),
                     "got %r" % got.get("cookie")),
                    # opaque origin means same-origin reads are never authenticated
                    ("%s: the document has an opaque origin" % label,
                     got.get("origin") == "null", "origin %r" % got.get("origin")),
                ]
                for name, ok, detail in want:
                    checks += 1
                    if not ok:
                        failures.append(name)
                        say("FAIL %s (%s)" % (name, detail))

                # From an opaque origin this either fails outright (CORS: the
                # board sends no Access-Control-Allow-Origin) or comes back 401
                # because no cookie was attached. Either is the point; 200 would
                # be the bug.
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
                    failures.append("%s: the sandboxed page read /api/status as the visitor" % label)
                    say("FAIL %s: the sandboxed page read /api/status as the visitor" % label)
                elif reach != "status:401" and not str(reach).startswith("blocked:"):
                    failures.append("%s: sandboxed fetch('/api/status') -> %r" % (label, reach))
                    say("FAIL %s: sandboxed fetch('/api/status') -> %r" % (label, reach))
                else:
                    say("ok   %s: sandboxed fetch('/api/status') -> %s" % (label, str(reach)[:90]))

                errs = await js("(window.__errs || []).slice(0, 3)") or []
                checks += 1
                if errs:
                    failures.append("%s page errors: %s" % (label, "; ".join(str(e)[:120] for e in errs)))
                    say("FAIL %s threw: %s" % (label, "; ".join(str(e)[:120] for e in errs)))

                checks += 1
                noise = [(kind, text) for kind, text in pbc.bad_events(events)]
                if noise:
                    failures.append("%s console: %s" % (
                        label, "; ".join("%s %s" % (k, t[:100]) for k, t in noise)))
                    say("FAIL %s console: %s" % (
                        label, "; ".join("%s %s" % (k, t[:100]) for k, t in noise)))

                for name, ok, detail in want:
                    if ok:
                        say("ok   %-46s %s" % (name, detail))
    finally:
        chrome.terminate()
        try:
            chrome.wait(timeout=10)
        except Exception:
            chrome.kill()
    return checks


def write_page(board, cookie, mark):
    return call(
        board, "PUT", "/api/workspace/file",
        {"project": PROJECT, "path": PAGE, "text": probe_html(mark)}, cookie,
    )


def csp_checks(head, url, failures):
    """Two assertions about the header the board sends with an app page."""
    checks = 0
    csp = head.get("content-security-policy", "")
    checks += 1
    if "sandbox" not in csp:
        failures.append("%s has no sandbox CSP (got %r)" % (url, csp))
        say("FAIL %s has no sandbox CSP (got %r)" % (url, csp))
    else:
        say("ok   %s carries CSP %r" % (url, csp[:90]))
    checks += 1
    # allow-same-origin next to allow-scripts would hand the sandbox back its
    # origin, and with it the visitor's session. That word must not be there.
    if "allow-same-origin" in csp:
        failures.append("%s grants allow-same-origin, which cancels the sandbox" % url)
        say("FAIL %s grants allow-same-origin, which cancels the sandbox" % url)
    else:
        say("ok   %s does not grant allow-same-origin" % url)
    return checks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", default=os.environ.get("ESP32_HOST", "192.168.1.63"))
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
        # 项目名额是产品上限（4 个），板子上有四个真项目时这个探针就无处落脚。
        # 这是板子的状态，不是沙箱坏了 —— 说清楚再退出 0，别把整套巡检染红。
        if "已满" in raw or "full" in raw:
            say("SKIP the board already holds all of its projects: %s" % raw[:120])
            say("     free a slot at /studio and run this again")
            return 0
        failures.append("create project -> %r %s" % (status, raw[:120]))
        return 1

    status, _, raw = write_page(args.board, cookie, "draft")
    checks += 1
    if status != 200:
        say("FAIL write %s -> %r %s" % (PAGE, status, raw[:160]))
        return 1
    say("ok   probe page written (%d)" % status)

    draft_url = "/a/%s/%s?draft=1" % (PROJECT, PAGE)
    status, head, html = call(args.board, "GET", draft_url)
    checks += 1
    if status != 200 or ("script ran" not in html and "booting" not in html):
        say("FAIL GET %s -> %r %r" % (draft_url, status, html[:160]))
        return 1
    checks += csp_checks(head, draft_url, failures)

    # Publish what is on disk now, but with the other marker - so the published
    # leg can tell "the server reads the file each time" from "the server kept a
    # copy at publish time".
    status, _, raw = write_page(args.board, cookie, "published")
    checks += 1
    if status != 200:
        say("FAIL rewrite for publish -> %r %s" % (status, raw[:160]))
        return 1
    status, _, raw = call(args.board, "POST", "/api/workspace/snapshot",
                          {"name": PROJECT, "label": "sandbox check"}, cookie)
    checks += 1
    version = json.loads(raw).get("id") if raw.strip().startswith("{") else None
    if status != 200 or not version:
        failures.append("snapshot -> %r %s" % (status, raw[:160]))
        say("FAIL snapshot -> %r %s" % (status, raw[:160]))
        return 1
    say("ok   snapshot %r" % (version,))
    status, _, raw = call(args.board, "POST", "/api/workspace/publish",
                          {"name": PROJECT, "version": version}, cookie)
    checks += 1
    if status != 200:
        failures.append("publish -> %r %s" % (status, raw[:160]))
        say("FAIL publish -> %r %s" % (status, raw[:160]))
        return 1
    say("ok   published version %r" % (version,))

    pub_url = "/a/%s/" % PROJECT
    status, head, html = call(args.board, "GET", pub_url)
    checks += 1
    if status != 200:
        failures.append("GET %s -> %r %s" % (pub_url, status, html[:120]))
        say("FAIL GET %s -> %r %s" % (pub_url, status, html[:120]))
    elif 'id="build"' not in html:
        failures.append("GET %s did not serve the probe page (%r)" % (pub_url, html[:120]))
        say("FAIL GET %s did not serve the probe page (%r)" % (pub_url, html[:120]))
    elif ">published<" not in html:
        failures.append("the published copy is not the one that was published")
        say("FAIL the published copy is not the one that was published")
    else:
        say("ok   %s serves the published copy, anonymously (%d)" % (pub_url, status))
    checks += csp_checks(head, pub_url, failures)

    # Editing the file after the publish must not leak into the published copy:
    # a visitor keeps getting the version the operator pressed publish on. Put
    # the original draft text back, which also sets up the browser legs below.
    status, _, raw = write_page(args.board, cookie, "draft")
    checks += 1
    if status != 200:
        say("FAIL post-publish edit -> %r %s" % (status, raw[:160]))
        return 1
    status, _, html = call(args.board, "GET", pub_url)
    checks += 1
    if status != 200 or ">published<" not in html:
        failures.append("publishing did not freeze: %s now serves something else" % pub_url)
        say("FAIL publishing did not freeze: %s no longer serves the published copy" % pub_url)
    elif ">draft<" in html:
        failures.append("a later draft edit changed the published copy")
        say("FAIL a later draft edit changed the published copy")
    else:
        say("ok   the published copy stayed frozen after the file changed")

    legs = [
        ("draft", draft_url, "draft"),
        ("published", pub_url, "published"),
    ]
    checks += asyncio.run(browser_checks(args.board, *USER, failures, legs))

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

    # The app-management table is the other half of "leave nothing behind": a
    # record with errors on it outlives its project on purpose (that is what
    # the /apps page is for), so a scratch app would sit there taking one of
    # APMGR_MAX_APPS until the next reboot. Drop it and prove it is gone.
    status, _, raw = call(args.board, "DELETE", "/api/apps?name=" + PROJECT, None, cookie)
    checks += 1
    # 404 is the good news here: the record is gone (the board keeps it in RAM, so
    # a reboot between two runs leaves nothing to drop). Only a *failed* drop
    # matters, and the check below proves it either way.
    if status == 404:
        say("ok   no %s record to drop (the board already forgot it)" % PROJECT)
    elif status != 200:
        failures.append("cleanup: dropping the %s record -> %r %s" % (PROJECT, status, raw[:120]))
        say("FAIL cleanup: dropping the %s record -> %r %s" % (PROJECT, status, raw[:120]))
    else:
        say("ok   %s record dropped (%s)" % (PROJECT, raw.strip()[:60]))
    status, _, raw = call(args.board, "GET", "/api/apps", None, cookie)
    checks += 1
    if status != 200 or PROJECT in raw:
        failures.append("cleanup: %s is still in /api/apps -> %r %s" % (PROJECT, status, raw[:160]))
        say("FAIL cleanup: %s is still in /api/apps" % PROJECT)
    else:
        say("ok   /api/apps no longer lists %s" % PROJECT)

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
