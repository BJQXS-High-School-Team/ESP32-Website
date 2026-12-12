r"""Drive a real browser over the board's admin pages and say what broke.

    python -X utf8 tools/pages_browser_check.py [--board 192.168.1.63]
        [--user admin --pass iflytek2026] [--shots tools\shots] [--keep]
        [--mobile [WxH]]

Why this exists: every page-level test in `tools/*.js` runs against a fake DOM,
so "the script never ran in a browser" was an honest gap in ROADMAP. This tool
loads each page in headless Chrome through the DevTools protocol, waits for the
scripts to settle, and reports three things the fake DOM cannot: a real
exception, a real console error, and a page that stayed on "loading" forever.

Checks per page: the document parsed (not the login form), the body has text,
none of `Runtime.exceptionThrown` / console `error` / `Log.entryAdded: error`
fired, and any page-specific probe the table below asks for returns true.

With `--mobile` (default viewport 390x844, touch on, DPR 3) three more checks run
per page: the document must not scroll sideways, no button/input/select/textarea
may be smaller than 24x24 CSS px (WCAG 2.2's minimum target size; plain inline
links are exempt and not measured), and the page must carry a
`<meta name="viewport">`. That is what "the UI has never been opened on a phone"
was about — the board serves the same HTML to everyone, so layout is the only
thing that can differ.

It is read-only: it logs in once, loads pages, clicks at most a couple of
buttons that only re-read data. Nothing on the board changes.
"""

import os
import argparse
import asyncio
import base64
import json
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

try:
    import websockets
except ImportError:  # pragma: no cover - the harness does have it
    print("need the websockets package: python -m pip install websockets")
    raise SystemExit(2)

CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
ROOT = pathlib.Path(__file__).resolve().parent.parent

# (path, [ (label, js expression that must evaluate truthy) ... ], wait seconds)
# Keep probes on ids that exist in the source, because a renamed id should fail
# here rather than quietly pass.
# Both list pages start with a "读取中…" placeholder *and* may show it again while
# they re-fetch, so a probe that samples once is a race. This one waits inside the
# page for the placeholder to go away, then answers. Three seconds is long enough
# for a 900-byte /api/apps on a busy board and short enough to fail a dead page.
SETTLED = ("(async () => {"
           "  const t0 = Date.now();"
           "  for (;;) {"
           "    const e = document.querySelector('#list .empty');"
           "    if (!e || !e.textContent.includes('读取中')) return true;"
           "    if (Date.now() - t0 > 3000) return false;"
           "    await new Promise(r => setTimeout(r, 100));"
           "  }"
           "})()")


PAGES = [
    ("/", [
        ("AI window accepts a draft and survives minimize/restore",
         """(async function(){
           const form=document.getElementById('deskPrompt'), input=document.getElementById('deskDraft');
           if (!form || !input || form.hidden) return false;
           input.value='桌面交互回归验证';
           form.requestSubmit();
           for (let i=0;i<40;i++) {
             const box=document.querySelector('.desk-window.front');
             const pane=box?.querySelector('iframe')?.contentDocument;
             if (!input.value && pane?.getElementById('text')?.value==='桌面交互回归验证') {
               box.querySelector('[data-action=min]').click();
               if (!box.hidden) return false;
               document.querySelector('.desk-task[data-open]').click();
               const restored=!box.hidden && pane.getElementById('text').value==='桌面交互回归验证';
               box.querySelector('[data-action=close]').click();
               return restored && !document.querySelector('.desk-layer iframe');
             }
             await new Promise(resolve=>setTimeout(resolve,200));
           }
           return false;
         })()""", True),
    ], 2.0),
    ("/chat", [], 2.5, 60),
    ("/ai", [
        ("the suggestion chips are on screen",
         "(() => { const c=[...document.querySelectorAll('.chip')];"
         " return c.length>0 && c.every(x => x.getBoundingClientRect().height > 20); })()"),
        ("the composer fits the viewport",
         "(() => { const f=document.getElementById('text');"
         " if(!f) return false; const r=f.getBoundingClientRect();"
         " return r.height > 24 && r.top >= 0 && r.bottom <= innerHeight + 1; })()"),
    ], 1.5),
    ("/agent", [], 1.5),
    ("/monitor", [], 2.0),
    ("/config", [], 1.5),
    ("/accounts", [], 1.5),
    ("/skills", [
        # 这两条以前是裸语句（const …; expr）——Runtime.evaluate 当表达式求值，
        # 语句会被判 SyntaxError，于是页面明明正常也报失败。包成 IIFE 显式 return。
        ("the body card filled in",
         "(() => {\n"
         "  const t=document.getElementById('sktext');\n"
         "  const s=document.getElementById('skid');\n"
         "  return !!t && !!s && s.options.length > 0 && t.value.length > 40;\n"
         "})()"),
        ("the byte counter agrees",
         "(() => {\n"
         "  const c=document.getElementById('skcount');\n"
         "  return !!c && /\\d+ \\/ \\d+ 字节/.test(c.textContent);\n"
         "})()"),
    ], 2.5),
    ("/studio", [], 1.5),
    ("/knowledge", [
        ("knowledge list and search form are present",
         "(() => !!document.getElementById('kbSearch') && !!document.getElementById('kbItems'))()"),
    ], 1.5),
    ("/workflows", [("task list settled", SETTLED, True)], 2.0),
    ("/apps", [("app list settled", SETTLED, True)], 2.0),
    ("/backup", [
        # 这两条以前是一条：`getElementById('clCount')` —— 页面上没有这个 id
        # （它用的是 clInfo / clRows），`!c` 于是恒真，那条断言从来没检查过
        # 任何东西。现在改成查真按钮的状态：没选文件、没预演之前，"上传"和
        # "确认恢复"必须是灰的。
        ("confirm restore waits for a preview",
         "(() => {const a=document.getElementById('apply');"
         " const u=document.getElementById('upload');"
         " return !!a && !!u && a.disabled === true && u.disabled === true;})()"),
        ("the export button is armed",
         "(() => {const b=document.getElementById('export');"
         " return !!b && b.disabled === false;})()"),
    ], 2.0),
    ("/cloud", [], 2.0),
    ("/play", [], 1.5),
    ("/ota", [], 1.5),
]


class DevTools:
    def __init__(self, ws):
        self.ws = ws
        self.next_id = 0
        self.events = []

    async def call(self, method, **params):
        self.next_id += 1
        mid = self.next_id
        await self.ws.send(json.dumps({"id": mid, "method": method, "params": params}))
        while True:
            raw = await asyncio.wait_for(self.ws.recv(), timeout=30)
            msg = json.loads(raw)
            if msg.get("id") == mid:
                if "error" in msg:
                    raise RuntimeError("%s -> %s" % (method, msg["error"]))
                return msg.get("result", {})
            self.events.append(msg)

    async def drain(self, seconds):
        """Let events arrive for a while, then hand them back."""
        end = time.time() + seconds
        while True:
            left = end - time.time()
            if left <= 0:
                break
            try:
                raw = await asyncio.wait_for(self.ws.recv(), timeout=left)
            except asyncio.TimeoutError:
                break
            self.events.append(json.loads(raw))
        out, self.events = self.events, []
        return out


def start_chrome(port, profile):
    cmd = [
        CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
        "--no-first-run", "--no-default-browser-check", "--disable-extensions",
        "--disable-background-networking", "--mute-audio",
        "--user-data-dir=%s" % profile,
        "--remote-debugging-port=%d" % port,
        "about:blank",
    ]
    return subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def wait_for_devtools(port, seconds=20):
    end = time.time() + seconds
    url = "http://127.0.0.1:%d/json/version" % port
    while time.time() < end:
        try:
            with urllib.request.urlopen(url, timeout=1) as r:
                return json.loads(r.read().decode("utf-8"))
        except Exception:
            time.sleep(0.2)
    raise RuntimeError("Chrome did not open the DevTools port")


def new_target(port):
    url = "http://127.0.0.1:%d/json/new?about:blank" % port
    for method in ("PUT", "GET"):
        req = urllib.request.Request(url, method=method)
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return json.loads(r.read().decode("utf-8"))
        except urllib.error.HTTPError:
            continue
    raise RuntimeError("could not open a tab")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def bad_events(events):
    """Only what a person would call a breakage."""
    out = []
    for ev in events:
        method = ev.get("method")
        params = ev.get("params", {})
        if method == "Runtime.exceptionThrown":
            d = params.get("exceptionDetails", {})
            text = d.get("exception", {}).get("description") or d.get("text") or "exception"
            out.append(("exception", text.strip().splitlines()[0][:180]))
        elif method == "Runtime.consoleAPICalled" and params.get("type") == "error":
            parts = []
            for arg in params.get("args", [])[:3]:
                parts.append(str(arg.get("value", arg.get("description", ""))))
            out.append(("console", " ".join(parts).strip()[:180]))
        elif method == "Log.entryAdded":
            entry = params.get("entry", {})
            if entry.get("level") == "error":
                out.append(("log", (entry.get("text") or "")[:180]))
    return out


async def run(args):
    only = getattr(args, "only", [])
    show_probes = getattr(args, "show_probes", False)
    port = args.port or free_port()
    profile = pathlib.Path(tempfile.mkdtemp(prefix="dsh-chrome-"))
    chrome = start_chrome(port, profile)
    checks = 0
    failures = []
    try:
        wait_for_devtools(port)
        target = new_target(port)
        async with websockets.connect(target["webSocketDebuggerUrl"], max_size=1 << 24) as ws:
            dev = DevTools(ws)
            for m in ("Page.enable", "Runtime.enable", "Log.enable", "Network.enable"):
                await dev.call(m)
            #Collect errors thrown while the document parses: Runtime only sees
            #exceptions once its agent is attached to the page load.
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

            base = "http://%s" % args.board

            async def goto(url, settle):
                await dev.call("Page.navigate", url=url)
                await dev.drain(settle)

            async def js(expr, await_promise=False):
                res = await dev.call(
                    "Runtime.evaluate", expression=expr, returnByValue=True,
                    awaitPromise=await_promise,
                )
                if res.get("exceptionDetails"):
                    raise RuntimeError(str(res["exceptionDetails"])[:200])
                return res.get("result", {}).get("value")

            # Phone-shaped viewport (opt-in). The board serves the same HTML to
            # everyone, so the only thing that can go wrong on a phone is layout:
            # a table pushes the document wider than the screen, or a control
            # shrinks below a thumb. Both are measured below, per page.
            if args.mobile:
                width, height = args.mobile
                await dev.call(
                    "Emulation.setDeviceMetricsOverride",
                    width=width, height=height, deviceScaleFactor=3, mobile=True,
                )
                await dev.call("Emulation.setTouchEmulationEnabled", enabled=True, maxTouchPoints=5)
                print("phone viewport %dx%d" % (args.mobile[0], args.mobile[1]))

            await goto(base + "/login", 1.0)
            creds = json.dumps({"user": args.user, "pass": args.password})
            login = await js(
                "(async () => {"
                "  const r = await fetch('/api/login', {method:'POST',"
                "    headers:{'Content-Type':'application/json'}, body: %s});"
                "  return r.status;"
                "})()" % json.dumps(creds),
                await_promise=True,
            )
            checks += 1
            if login != 200:
                print("FAIL login -> status %r (want 200)" % (login,))
                failures.append("login")
            else:
                print("login ok (%s)" % args.user)

            for entry in [p for p in PAGES if not only or p[0] in only]:
                path, probes, settle = entry[0], entry[1], entry[2]
                # /chat 是一屏聊天室：没消息时正文只有标题、空态与输入框，
                # 加起来 80 来个字，120 的门槛对它是错的尺子。
                min_text = entry[3] if len(entry) > 3 else 120
                events_before = await dev.drain(0.05)
                await goto(base + path, settle)
                events = await dev.drain(0.4)
                info = await js(
                    "(() => {const b=document.body;"
                    " return {title: document.title || '',"
                    " text: (b && b.innerText || '').trim().length,"
                    " login: !!document.getElementById('pass2'),"
                    " nodes: document.querySelectorAll('*').length};})()"
                )
                label = path
                problems = []
                checks += 1
                sessions = None
                for attempt in range(6):
                    try:
                        sessions = await js("fetch('/api/session').then(r => r.status)",
                                            await_promise=True)
                        break
                    except RuntimeError:
                        # A page that polls while the board is busy can lose a
                        # request for a second or two. Six tries over ~12 s tells
                        # that apart from a board that is not answering at all;
                        # three tries over 4.5 s called /apps broken on 2026-12-09
                        # while `curl /api/apps` was already back to 841 ms.
                        if attempt == 5:
                            problems.append("session check never answered (6 tries over ~12 s)")
                        await dev.drain(2.0)
                if sessions is not None and sessions != 200:
                    problems.append("session gone after the page loaded (status %r)" % (sessions,))
                if info["nodes"] < 15:
                    problems.append("only %r elements" % info["nodes"])
                if info["text"] < min_text:
                    # The body may still have been filling when the first sample
                    # was taken (a page that fetches its rows shows a placeholder
                    # first). One more look before calling it empty.
                    await dev.drain(1.5)
                    info = await js(
                        "(() => {const b=document.body;"
                        " return {title: document.title || '',"
                        " text: (b && b.innerText || '').trim().length,"
                        " login: !!document.getElementById('pass2'),"
                        " nodes: document.querySelectorAll('*').length};})()"
                    )
                    if info["nodes"] < 15:
                        problems.append("only %r elements" % info["nodes"])
                    if info["text"] < min_text:
                        problems.append("body text only %r chars" % info["text"])
                if info["login"]:
                    problems.append("shows the login form (session lost)")
                errs = await js("(window.__errs || []).slice(0, 3)") or []
                for text in errs:
                    problems.append("page error: %s" % str(text)[:160])
                for kind, text in bad_events(events_before + events):
                    problems.append("%s: %s" % (kind, text))
                for probe in probes:
                    name, expr = probe[0], probe[1]
                    await_first = len(probe) > 2 and probe[2]
                    checks += 1
                    try:
                        ok = await js(expr, await_promise=await_first)
                        if show_probes:
                            print("     %-34s -> %r" % (name, ok))
                    except RuntimeError as exc:
                        ok = False
                        problems.append("%s: probe threw %s" % (name, exc))
                    if not ok:
                        problems.append("%s: false" % name)

                # One real click: the cloud backup card must answer on demand.
                # The cloud shelf lives behind a TLS round trip that currently
                # takes ~5 s, so poll instead of assuming a fixed settle time.
                if path == "/backup":
                    await js("const b=document.getElementById('clList'); if (b) b.click(); true")
                    # clLoad() 先把 #clInfo 写成"问服务器…"再发请求，所以"非空"
                    # 不是"答完了"。等到文字不再等于那个中间态为止。
                    clicked = ""
                    for _ in range(20):
                        await dev.drain(0.8)
                        clicked = await js(
                            "(() => {const i=document.getElementById('clInfo');"
                            " return i ? String(i.textContent || '').trim() : '';})()"
                        )
                        if clicked and clicked != "问服务器…":
                            break
                    checks += 1
                    if not clicked:
                        diag = await js(
                            "(() => ({btn: !!document.getElementById('clList'),"
                            " info: !!document.getElementById('clInfo'),"
                            " rows: (document.getElementById('clRows') || {children:[]}).children.length}))()"
                        )
                        problems.append("clList click left #clInfo empty (%s)" % (diag,))
                    elif "失败" in clicked or "连不上" in clicked:
                        problems.append("clList click reported: %s" % clicked[:80])

                    # 再点一次恢复路径上"只读"的那一半：每行第一个按钮是"预演"，
                    # 它把整包从云端拉下来、算出会新增/覆盖多少，一个字节都不写。
                    # 这是唯一能在真浏览器里证明"取回"按钮接对了的办法 —— "取回"会
                    # 覆盖这块板子，不应该是巡检会点的东西。
                    rows = 0
                    for _ in range(30):
                        rows = await js(
                            "(() => {const r=document.getElementById('clRows');"
                            " return r ? r.children.length : 0;})()")
                        if rows:
                            break
                        await dev.drain(1.0)
                    if rows:
                        await js(
                            "(() => {const r=document.getElementById('clRows');"
                            " if (!r || !r.children.length) return false;"
                            " const b=r.children[0].querySelectorAll('button')[0];"
                            " if (!b) return false; b.click(); return true;})()")
                        said = ""
                        for _ in range(45):
                            await dev.drain(1.0)
                            said = await js(
                                "(() => {const m=document.getElementById('clMsg');"
                                " return m ? String(m.textContent || '').trim() : '';})()")
                            if "预演完了" in said or "失败" in said or "连不上" in said:
                                break
                        checks += 1
                        if "预演完了" not in said:
                            problems.append("the dry run never finished (%r)" % (said[:80],))
                        elif "没有任何东西被写进去" not in said:
                            problems.append("the dry run did not say it wrote nothing (%r)"
                                            % (said[:80],))
                        else:
                            print("     dry run from the cloud row: %s" % said[:70])
                    else:
                        # 架子上没有备份时不该算"点过了"。把原因说出来，别让它静默通过。
                        empty = await js(
                            "(() => {const i=document.getElementById('clInfo');"
                            " return i ? String(i.textContent || '').trim() : '';})()")
                        print("     no cloud row to dry-run (%r)" % (empty[:60],))
                        checks += 1
                        if "还没有备份" not in (empty or ""):
                            problems.append("no cloud backups shown, and the page did not say "
                                            "the shelf is empty (%r)" % (empty[:60],))

                if args.mobile:
                    # Two phone-only breakages, both cheap to state and cheap to
                    # check: the document is wider than the screen (something
                    # refuses to shrink), or a control a finger has to hit is
                    # smaller than 24x24 CSS px (WCAG 2.2 SC 2.5.8's minimum).
                    # Plain links are left out on purpose: they are inline text
                    # and the spec exempts them, while a 13 px checkbox is a
                    # real miss.
                    probe_js = (
                        "(() => {const de=document.documentElement;"
                        " const small=[];"
                        " const sel='button,select,input,textarea';"
                        " document.querySelectorAll(sel).forEach(e => {"
                        "  const r=e.getBoundingClientRect();"
                        "  if (!r.width && !r.height) return;"
                        "  const st=getComputedStyle(e);"
                        "  if (st.visibility==='hidden'||st.display==='none') return;"
                        "  if (r.width < 24 || r.height < 24) {"
                        "   small.push((e.tagName+'#'+(e.id||'')+' '"
                        "     +Math.round(r.width)+'x'+Math.round(r.height)).slice(0,48));"
                        "  }});"
                        " return {over: de.scrollWidth - window.innerWidth,"
                        "  small: small.slice(0,4), smallCount: small.length,"
                        "  viewport: !!document.querySelector('meta[name=viewport]')};})()"
                    )
                    # A page whose kit stylesheet is still in flight measures
                    # unstyled. Five tries over 1.5 s is cheaper than a red suite;
                    # a sheet that never arrives fails all five.
                    layout = None
                    for _attempt in range(5):
                        layout = await js(probe_js)
                        if not layout["smallCount"]:
                            break
                        # A missing sheet leaves every icon button at text size;
                        # one small control on its own is a real finding.
                        if layout["smallCount"] < 2:
                            break
                        await dev.drain(0.3)
                    checks += 1
                    if layout["over"] > 1:
                        problems.append("phone layout scrolls sideways by %r px" % layout["over"])
                    checks += 1
                    if layout["smallCount"]:
                        problems.append("%d control(s) under 24 px: %s"
                                        % (layout["smallCount"], ", ".join(layout["small"])))
                    checks += 1
                    if not layout["viewport"]:
                        problems.append("no <meta name=viewport>")

                if args.shots:
                    args.shots.mkdir(parents=True, exist_ok=True)
                    png = await dev.call("Page.captureScreenshot", format="png")
                    name = (path.strip("/").replace("/", "_") or "root") + ".png"
                    (args.shots / name).write_bytes(base64.b64decode(png["data"]))
                    checks += 1

                if problems:
                    failures.append(label)
                    print("FAIL %-11s [%s] %s" % (label, info["title"][:28], "; ".join(problems)))
                else:
                    print("ok   %-11s %4d chars %4d nodes" % (label, info["text"], info["nodes"]))

        # A page that fails inside the sweep may simply have lost a request while
        # the previous page was still holding its sockets; the same page on its own
        # tells the two apart. One retry, and a page that is really broken fails
        # both times - measured on 2026-12-12: /apps failed once in fourteen pages
        # and answered every probe when asked alone a minute later.
        if failures and not only and not args.no_recheck:
            print()
            print("re-checking %d failed page(s) on their own" % len(failures))
            still_bad = []
            for label in failures:
                cmd = [sys.executable, "-X", "utf8", __file__,
                       "--board", base.split("//")[-1], "--only", label,
                       "--user", args.user, "--pass", args.password, "--no-recheck"]
                if args.mobile:
                    cmd += ["--mobile", "%dx%d" % args.mobile]
                proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
                if proc.returncode == 0:
                    print("ok   %-11s (re-check alone)" % label)
                else:
                    still_bad.append(label)
                    tail = [ln for ln in proc.stdout.strip().splitlines() if ln.startswith("FAIL")]
                    print("FAIL %-11s (re-check alone) %s" % (label, tail[-1] if tail else ""))
            failures = still_bad

        print()
        if failures:
            print("PAGES FAILED (%d check(s) ran, %d page(s) bad): %s"
                  % (checks, len(failures), ", ".join(failures)))
            return 1
        print("PAGES OK (%d checks)" % checks)
        return 0
    finally:
        chrome.terminate()
        try:
            chrome.wait(timeout=10)
        except subprocess.TimeoutExpired:
            chrome.kill()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", default=os.environ.get("ESP32_HOST", "192.168.1.63"))
    ap.add_argument("--user", default="admin")
    ap.add_argument("--pass", dest="password", default="iflytek2026")
    ap.add_argument("--port", type=int, default=0, help="DevTools port (0 = pick a free one)")
    ap.add_argument("--shots", type=pathlib.Path, default=None, help="also save PNGs here")
    ap.add_argument("--mobile", nargs="?", const="390x844", default=None, metavar="WxH",
                    help="also check the phone layout at this viewport (default 390x844)")
    ap.add_argument("--keep", action="store_true", help="leave Chrome running (debugging)")
    ap.add_argument("--only", default="", metavar="PATHS",
                    help="只跑这些页面（逗号分隔，例如 /ai,/skills）——调一个页面时不用等 15 个")
    ap.add_argument("--no-recheck", action="store_true",
                    help="do not retry a failed page on its own")
    ap.add_argument("--show-probes", action="store_true",
                    help="把每条探针的返回值也打出来（探针返回字符串时尤其有用）")
    args = ap.parse_args()
    if args.mobile:
        try:
            width, height = (int(v) for v in args.mobile.lower().split("x", 1))
        except ValueError:
            print("--mobile wants WxH, got %r" % args.mobile)
            return 2
        if width < 240 or height < 320:
            print("--mobile wants a real phone viewport, got %dx%d" % (width, height))
            return 2
        args.mobile = (width, height)
    args.only = [p.strip() for p in args.only.split(",") if p.strip()]
    if not pathlib.Path(CHROME).exists():
        print("Chrome not found at %s" % CHROME)
        return 2
    return asyncio.run(run(args))


if __name__ == "__main__":
    sys.exit(main())
