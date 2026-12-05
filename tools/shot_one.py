"""One-off: render a game page as-is at a given size (narrow-phone check)."""

import os
import subprocess
import sys

CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"

name = sys.argv[1]
w, h = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (390, 844)
src = os.path.abspath(os.path.join("games", name + ".html"))
out = os.path.abspath(os.path.join("docs", "games", "no-ar", "%s-%dx%d.png" % (name, w, h)))
cmd = [
    CHROME, "--headless=old", "--disable-gpu", "--hide-scrollbars",
    "--force-device-scale-factor=1", f"--window-size={w},{h}",
    "--virtual-time-budget=2500", f"--screenshot={out}",
    "file:///" + src.replace(os.sep, "/"),
]
proc = subprocess.run(cmd, capture_output=True, timeout=120)
print(name, "written" if os.path.exists(out) else "FAILED",
      (proc.stderr or b"").decode("utf-8", "replace").strip().splitlines()[-1:])
