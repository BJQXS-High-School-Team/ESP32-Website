"""Three clients, one board: nobody should get a 503, and each keeps its own thread."""

import json
import sys
import threading
import time
import urllib.request

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://192.168.1.59"
HOST = "www.iflytek.com"


def req(path, data=None, timeout=30):
    body = json.dumps(data).encode() if data is not None else None
    r = urllib.request.Request(
        BASE + path,
        data=body,
        headers={"Host": HOST, "Content-Type": "application/json"} if body else {"Host": HOST},
    )
    return urllib.request.urlopen(r, timeout=timeout)


def stream(path, payload, label, out):
    started = time.time()
    kinds, first, text, queue, errs = {}, None, 0, 0, []
    try:
        with req(path, payload, timeout=240) as r:
            code = r.status
            for raw in r:
                if first is None:
                    first = time.time() - started
                line = raw.decode("utf-8", "replace").strip()
                if not line.startswith("data:"):
                    continue
                ev = json.loads(line[5:].strip())
                kind = ev.get("t")
                kinds[kind] = kinds.get(kind, 0) + 1
                if kind == "text":
                    text += len(ev.get("d") or "")
                elif kind == "queue":
                    queue += 1
                elif kind == "err":
                    errs.append(ev.get("d") or "")
    except urllib.error.HTTPError as exc:
        code = exc.code
        errs.append("HTTP %d %s" % (exc.code, exc.read()[:120]))
    except Exception as exc:  # noqa: BLE001
        code = 0
        errs.append(type(exc).__name__)
    out.append((label, code, time.time() - started, first, kinds, text, queue, errs))


def state(sid):
    with req("/api/agent/state?s=" + sid) as r:
        st = json.load(r)
    msgs = st.get("messages") or []
    last = msgs[-1]["content"][:40] if msgs else ""
    print("  %-9s session=%s msgs=%d last=%r" % (sid, st.get("session"), len(msgs), last))


def run(jobs, title):
    print("\n== %s ==" % title)
    res = []
    threads = [threading.Thread(target=stream, args=(p, b, l, res)) for l, p, b in jobs]
    t0 = time.time()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    for label, code, took, first, kinds, text, queue, errs in sorted(res, key=lambda r: r[2]):
        print("  %-9s http=%-3s %5.1fs first=%s queue=%d text=%d err=%s" % (
            label, code, took, "%.1fs" % first if first is not None else "-", queue, text, errs[:1]))
    print("  wall %.1fs" % (time.time() - t0))


CHAT = {"model": "deepseek/deepseek-v4.1-flash", "prompt": "用一句话说明你在做什么"}

run([
    ("ai-1", "/api/ai", dict(CHAT, session="z1")),
    ("ai-2", "/api/ai", dict(CHAT, session="z2")),
    ("ai-3", "/api/ai", dict(CHAT, session="z3")),
], "three /api/ai at once")

run([
    ("ag-1", "/api/agent", {"prompt": "报一下空闲堆内存，一句话", "session": "trip-a"}),
    ("ag-2", "/api/agent", {"prompt": "报一下当前 IP，一句话", "session": "trip-b"}),
    ("ag-3", "/api/agent", {"prompt": "报一下运行了多久，一句话", "session": "trip-c"}),
], "three /api/agent at once")

time.sleep(2)
for sid in ("trip-a", "trip-b", "trip-c"):
    state(sid)

with req("/api/status") as r:
    st = json.load(r)
print("\nheap now", st["heap"], "uptime", st["uptime"])
