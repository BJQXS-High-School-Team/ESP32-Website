"""Two clients at once: the second should get queue frames, then run."""

import json
import sys
import threading
import time
import urllib.request

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://192.168.1.59"
HOST = "www.iflytek.com"


def status():
    req = urllib.request.Request(BASE + "/api/status", headers={"Host": HOST})
    with urllib.request.urlopen(req, timeout=10) as r:
        return json.load(r)


def stream(path, payload, label):
    body = json.dumps(payload).encode()
    req = urllib.request.Request(
        BASE + path, data=body, headers={"Host": HOST, "Content-Type": "application/json"}
    )
    started = time.time()
    kinds, first_byte, text, errs, queues = {}, None, 0, [], 0
    try:
        with urllib.request.urlopen(req, timeout=240) as r:
            for raw in r:
                if first_byte is None:
                    first_byte = time.time() - started
                line = raw.decode("utf-8", "replace").strip()
                if not line.startswith("data:"):
                    continue
                ev = json.loads(line[5:].strip())
                kind = ev.get("t")
                kinds[kind] = kinds.get(kind, 0) + 1
                if kind == "text":
                    text += len(ev.get("d") or "")
                elif kind == "err":
                    errs.append(ev.get("d") or "")
                elif kind == "queue":
                    queues += 1
    except Exception as exc:  # noqa: BLE001
        errs.append("EXC:%s" % type(exc).__name__)
        kinds["exc"] = 1
    print("%-7s %5.1fs first-byte=%s frames=%s text=%d queue=%d err=%s" % (
        label, time.time() - started,
        "%.1fs" % first_byte if first_byte is not None else "-",
        kinds, text, queues, errs[:2]))


def state(sid):
    req = urllib.request.Request(BASE + "/api/agent/state?s=" + sid, headers={"Host": HOST})
    with urllib.request.urlopen(req, timeout=10) as r:
        st = json.load(r)
    print("  state %-8s session=%s running=%s msgs=%d" % (
        sid, st.get("session"), st.get("running"), len(st.get("messages") or [])))


CHAT = {"prompt": "用一句话说明你在做什么", "model": "deepseek/deepseek-v4.1-flash"}


def run(jobs, title):
    print("\n== %s ==" % title)
    before = status()
    threads = [threading.Thread(target=stream, args=(p, b, l)) for l, p, b in jobs]
    t0 = time.time()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    print("  wall %.1fs" % (time.time() - t0))
    time.sleep(2)
    after = status()
    print("  heap idle free=%s block=%s | now free=%s block=%s min=%s uptime=%s" % (
        before["heap"]["free"], before["heap"]["block"], after["heap"]["free"],
        after["heap"]["block"], after["heap"]["min"], after["uptime"]))


run([
    ("ai1", "/api/ai", dict(CHAT, session="q1")),
    ("ai2", "/api/ai", dict(CHAT, session="q2")),
], "two /api/ai at once")

run([
    ("agA", "/api/agent", {"prompt": "看一下堆内存，一句话回答", "session": "probe-a"}),
    ("agB", "/api/agent", {"prompt": "读一下设备状态，一句话总结", "session": "probe-b"}),
], "two /api/agent at once")

time.sleep(2)
for sid in ("probe-a", "probe-b"):
    state(sid)
