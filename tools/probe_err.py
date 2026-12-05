"""Show what the board actually says when two clients talk at once."""

import json
import sys
import threading
import time
import urllib.request

BASE = sys.argv[1] if len(sys.argv) > 1 else "http://192.168.1.59"
HOST = "www.iflytek.com"


def stream(path, payload, label):
    body = json.dumps(payload).encode()
    req = urllib.request.Request(
        BASE + path, data=body, headers={"Host": HOST, "Content-Type": "application/json"}
    )
    started = time.time()
    out = []
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            for raw in r:
                line = raw.decode("utf-8", "replace").strip()
                if line.startswith("data:"):
                    ev = json.loads(line[5:].strip())
                    if ev.get("t") in ("err", "end", "step"):
                        out.append("%s:%s" % (ev.get("t"), (ev.get("d") or "")[:120]))
    except Exception as exc:  # noqa: BLE001
        out.append("EXC:%s:%s" % (type(exc).__name__, exc))
    print("%-7s %5.1fs %s" % (label, time.time() - started, out))


def state(sid):
    req = urllib.request.Request(BASE + "/api/agent/state?s=" + sid, headers={"Host": HOST})
    with urllib.request.urlopen(req, timeout=10) as r:
        st = json.load(r)
    print("state %-8s session=%s running=%s messages=%s" % (
        sid, st.get("session"), st.get("running"), len(st.get("messages") or [])))


CHAT = {"prompt": "用一句话说明你在做什么", "model": "deepseek/deepseek-v4.1-flash"}

jobs = [
    ("ai1", "/api/ai", dict(CHAT, session="pa1")),
    ("ai2", "/api/ai", dict(CHAT, session="pa2")),
]
threads = [threading.Thread(target=stream, args=(p, b, l)) for l, p, b in jobs]
for t in threads:
    t.start()
for t in threads:
    t.join()

time.sleep(4)
for sid in ("probe-a", "probe-b", "pa1", "pa2"):
    state(sid)
