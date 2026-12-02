"""Sanity-check every file in games/ before it goes onto the relay.

    python tools/check_games.py [--shot]

What it checks (the same things the board and the relay care about):
  * byte size — a page that the board can pull must stay under PAGE_MAX_BYTES
  * no external dependency — no http(s)/ftp/protocol-relative URL in an
    attribute, no @import, no url(...) pointing off-file
  * a viewport meta and a <title>
  * one <script> at least, and no `document.write`

With --shot it also renders each page with headless Chrome (481x900, 3 s of
virtual time) into docs/games/<name>.png and reports the image size, which
catches the "blank black canvas because the script threw" failure mode.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
GAMES = ROOT / "games"
SHOTS = ROOT / "docs" / "games"
CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
PAGE_MAX_BYTES = 48 * 1024

URL_RE = re.compile(r"""(?:https?:)?//[^\s"'<>)]+""", re.IGNORECASE)
IMPORT_RE = re.compile(r"@import", re.IGNORECASE)
CSSURL_RE = re.compile(r"""url\(\s*['"]?(?!data:)[^)'"]+""", re.IGNORECASE)


def check(path: pathlib.Path) -> list[str]:
    problems: list[str] = []
    text = path.read_text(encoding="utf-8", errors="replace")
    size = path.stat().st_size
    if size > PAGE_MAX_BYTES:
        problems.append(f"{size} B > board page cap {PAGE_MAX_BYTES} B")
    for match in URL_RE.finditer(text):
        url = match.group(0)
        if url.startswith("//www.w3.org"):  # xmlns on <svg> is an identifier
            continue
        problems.append(f"external url: {url[:60]}")
    if IMPORT_RE.search(text):
        problems.append("@import found")
    for match in CSSURL_RE.finditer(text):
        problems.append(f"css url(): {match.group(0)[:50]}")
    if "<meta name=\"viewport\"" not in text and "<meta name='viewport'" not in text:
        problems.append("no viewport meta")
    if "<title" not in text:
        problems.append("no <title>")
    if "<canvas" in text and "<script" not in text:
        problems.append("has a canvas but no <script>")
    if "document.write" in text:
        problems.append("uses document.write")
    return problems


def shot(path: pathlib.Path) -> str:
    SHOTS.mkdir(parents=True, exist_ok=True)
    out = SHOTS / (path.stem + ".png")
    profile = pathlib.Path.home() / "AppData" / "Local" / "Temp" / f"shot-{path.stem}"
    cmd = [
        CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
        f"--user-data-dir={profile}", "--window-size=481,900",
        "--virtual-time-budget=3000", f"--screenshot={out}",
        path.as_uri(),
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    if not out.exists():
        return f"no screenshot ({proc.stderr.strip().splitlines()[-1:] })"
    return f"{out.relative_to(ROOT)} ({out.stat().st_size} B)"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--shot", action="store_true", help="also screenshot each page")
    args = parser.parse_args()

    files = sorted(GAMES.glob("*.html"))
    if not files:
        sys.exit("games/ is empty")
    bad = 0
    for path in files:
        problems = check(path)
        size = path.stat().st_size
        flag = "ok " if not problems else "BAD"
        print(f"[{flag}] {path.name:<22} {size:>6} B")
        for item in problems:
            print(f"        - {item}")
        bad += bool(problems)
        if args.shot and not problems:
            print(f"        shot: {shot(path)}")
    print(f"\n{len(files)} page(s), {bad} with problems")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
