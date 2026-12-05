"""Render each game in a browser that ignores `aspect-ratio`.

The complaint was a blank stage on a real phone. The three failing pages sized
their stage only through `aspect-ratio`, which older mobile browsers drop, so the
canvas was 0 px tall. This script strips `aspect-ratio` from a copy of every game
and screenshots it: if the fallback height works the scene is still there.
"""

import io
import os
import re
import subprocess
import sys

CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
OUT = os.path.join("docs", "games", "no-ar")
TMP = os.path.join("tools", "_no_ar")

GAMES = sys.argv[1:] or [
    "lantern-run", "crypt-run", "pipe-works", "gravity-well",
    "neon-break", "pulse-grid", "stack-tower", "block-fall", "orbital-siege",
    "neon-drift", "duel-pool", "duel-c4", "duel-memory", "duel-tug",
]


def shot(src, out, w, h):
    out = os.path.abspath(out)
    cmd = [
        CHROME, "--headless=old", "--disable-gpu", "--hide-scrollbars",
        "--force-device-scale-factor=1", f"--window-size={w},{h}",
        "--virtual-time-budget=2500", f"--screenshot={out}",
        f"file:///{os.path.abspath(src).replace(os.sep, '/')}",
    ]
    proc = subprocess.run(cmd, capture_output=True, timeout=120)
    err = (proc.stderr or b"").decode("utf-8", "replace").strip().splitlines()[-1:]
    return os.path.exists(out), err


def main():
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(TMP, exist_ok=True)
    for name in GAMES:
        src = os.path.join("games", name + ".html")
        text = io.open(src, encoding="utf-8").read()
        bare = re.sub(r"aspect-ratio\s*:[^;}]*[;]?", "", text)
        copy = os.path.join(TMP, name + ".html")
        io.open(copy, "w", encoding="utf-8", newline="\n").write(bare)
        out = os.path.join(OUT, name + ".png")
        ok, err = shot(copy, out, 390, 844)
        size = os.path.getsize(out) if ok else 0
        print("%-14s %s %6d B %s" % (name, "ok " if ok else "FAIL", size, "" if ok else err))
    print("\n→", OUT)


if __name__ == "__main__":
    main()
