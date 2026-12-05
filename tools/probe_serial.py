"""Capture the board's serial log while a probe runs."""

import json
import sys
import threading
import time
import urllib.request

import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "COM5"
BASE = "http://192.168.1.59"
HOST = "www.iflytek.com"
OUT = r"docs\_serial_concurrency.log"

lines = []
stop = False


def reader():
    with serial.Serial(PORT, 115200, timeout=0.3) as ser:
        while not stop:
            raw = ser.readline()
            if not raw:
                continue
            text = raw.decode("utf-8", "replace").rstrip()
            if text:
                lines.append(text)


t = threading.Thread(target=reader, daemon=True)
t.start()
time.sleep(1.0)


def stream(path, payload, label):
    body = json.dumps(payload).encode()
    req = urllib.request.Request(
        BASE + path, data=body, headers={"Host": HOST, "Content-Type": "application/json"}
    )
    started = time.time()
    marks = []
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            for raw in r:
                line = raw.decode("utf-8", "replace").strip()
                if line.startswith("data:"):
                    ev = json.loads(line[5:].strip())
                    if ev.get("t") in ("err", "end"):
                        marks.append("%s:%s" % (ev.get("t"), ev.get("d") or ""))
    except Exception as exc:  # noqa: BLE001
        marks.append("EXC:%s" % type(exc).__name__)
    print("%-6s %5.1fs %s" % (label, time.time() - started, marks))


CHAT = {"prompt": "用一句话说明你在做什么", "model": "deepseek/deepseek-v4.1-flash"}
jobs = [
    ("ai1", "/api/ai", dict(CHAT, session="pa1")),
    ("ai2", "/api/ai", dict(CHAT, session="pa2")),
]
threads = [threading.Thread(target=stream, args=(p, b, l)) for l, p, b in jobs]
for th in threads:
    th.start()
for th in threads:
    th.join()

time.sleep(3)
stop = True
t.join(timeout=2)
with open(OUT, "w", encoding="utf-8", newline="\n") as fh:
    fh.write("\n".join(lines))
print("captured %d lines -> %s" % (len(lines), OUT))
