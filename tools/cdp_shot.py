"""Screenshot a page through the Chrome DevTools Protocol.

Usage: python tools/cdp_shot.py URL OUT.png [width] [height] [delay_s] [--eval "js"]

Launches headless Chrome with a real layout viewport (no device-scale tricks),
optionally evaluates JS (printed to stdout), then captures a screenshot. Used to
verify the board's pages on the real device without a desktop browser session.
"""

import json
import os
import shutil
import subprocess
import sys
import time
import urllib.request

import websocket

CHROME = os.environ.get("CHROME_PATH") or ""
PORT = 9333


def find_chrome():
    """Locates Chrome: CHROME_PATH, PATH, then the usual install locations."""
    if CHROME:
        return CHROME
    for name in ("chrome", "google-chrome", "chromium", "chromium-browser",
                 "msedge", "microsoft-edge"):
        found = shutil.which(name)
        if found:
            return found
    candidates = [
        r"C:\Program Files\Google\Chrome\Application\chrome.exe",
        r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
        "/usr/bin/google-chrome",
        "/usr/bin/chromium",
    ]
    for cand in candidates:
        if os.path.exists(cand):
            return cand
    sys.exit("Chrome not found; set CHROME_PATH=/path/to/chrome")


def http(path):
    with urllib.request.urlopen(f"http://127.0.0.1:{PORT}{path}", timeout=10) as r:
        return json.loads(r.read().decode("utf-8"))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    url, out = sys.argv[1], sys.argv[2]
    width = int(sys.argv[3]) if len(sys.argv) > 3 else 430
    height = int(sys.argv[4]) if len(sys.argv) > 4 else 900
    delay = float(sys.argv[5]) if len(sys.argv) > 5 else 3.0
    script = None
    if "--eval" in sys.argv:
        script = sys.argv[sys.argv.index("--eval") + 1]

    profile = os.path.join(os.environ.get("TEMP", "."), "cdp-shot-profile")
    proc = subprocess.Popen(
        [
            find_chrome(),
            "--headless=new",
            "--disable-gpu",
            "--hide-scrollbars",
            f"--remote-debugging-port={PORT}",
            f"--user-data-dir={profile}",
            f"--window-size={width},{height}",
            "about:blank",
        ],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        for _ in range(60):
            try:
                http("/json/version")
                break
            except Exception:
                time.sleep(0.25)

        tab = json.loads(
            urllib.request.urlopen(
                urllib.request.Request(
                    f"http://127.0.0.1:{PORT}/json/new?{urllib.parse.quote(url, safe=':/?=&%')}",
                    method="PUT",
                ),
                timeout=10,
            ).read().decode("utf-8")
        )
        ws = websocket.create_connection(tab["webSocketDebuggerUrl"], timeout=60)
        n = [0]

        def call(method, **params):
            n[0] += 1
            ws.send(json.dumps({"id": n[0], "method": method, "params": params}))
            while True:
                msg = json.loads(ws.recv())
                if msg.get("id") == n[0]:
                    return msg.get("result", {})

        call("Emulation.setDeviceMetricsOverride", width=width, height=height,
             deviceScaleFactor=1, mobile=False)
        call("Page.enable")
        call("Page.navigate", url=url)
        time.sleep(delay)

        if script:
            res = call("Runtime.evaluate", expression=script, returnByValue=True,
                       awaitPromise=True)
            print(json.dumps(res.get("result", {}).get("value"), ensure_ascii=False))

        shot = call("Page.captureScreenshot", format="png", captureBeyondViewport=False)
        import base64
        with open(out, "wb") as f:
            f.write(base64.b64decode(shot["data"]))
        print(f"wrote {out} ({os.path.getsize(out)} bytes)")
        ws.close()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except Exception:
            proc.kill()
    return 0


if __name__ == "__main__":
    import urllib.parse  # noqa: F401  (used above)
    sys.exit(main())
