"""Put every file in games/ onto the relay host as a published page.

    python tools/upload_games.py                # upload games/*.html
    python tools/upload_games.py --only arcade  # just one
    python tools/upload_games.py --list         # show what is up there

A page lands at https://esp32.zuoqirun.top/p/<name> and can also be pulled
into the board's PSRAM from /cloud (that is why each file must stay under the
board's PAGE_MAX_BYTES, 48 KB).
"""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import sys
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
GAMES = ROOT / "games"
SECRETS = ROOT / "include" / "Secrets.h"
DEFAULT_HOST = "https://esp32.zuoqirun.top"
PAGE_MAX_BYTES = 48 * 1024
NAME_RE = re.compile(r"^[a-z0-9._-]{1,24}$")


def host() -> str:
    return os.environ.get("ESP32_RELAY_HOST", DEFAULT_HOST).rstrip("/")


def board_key() -> str:
    key = os.environ.get("ESP32_BOARD_KEY")
    if key:
        return key.strip()
    if SECRETS.exists():
        m = re.search(r'#define\s+SECRET_BOARD_KEY\s+"([^"]+)"',
                      SECRETS.read_text(encoding="utf-8", errors="replace"))
        if m:
            return m.group(1).strip()
    sys.exit("no board key: set ESP32_BOARD_KEY or SECRET_BOARD_KEY in include/Secrets.h")


def request(method: str, path: str, data: bytes | None, key: str) -> tuple[int, str]:
    req = urllib.request.Request(f"{host()}{path}", data=data, method=method)
    req.add_header("X-Board-Key", key)
    if data is not None:
        req.add_header("Content-Type", "text/html; charset=utf-8")
    try:
        with urllib.request.urlopen(req, timeout=120) as resp:
            return resp.status, resp.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as err:
        return err.code, err.read().decode("utf-8", "replace")


def pages(key: str) -> list[dict]:
    status, body = request("GET", "/api/pages", None, key)
    if status != 200:
        sys.exit(f"list failed: {status} {body}")
    return json.loads(body).get("pages", [])


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", default=None, help="upload a single page name")
    parser.add_argument("--list", action="store_true", help="just list remote pages")
    args = parser.parse_args()

    key = board_key()
    if args.list:
        for item in pages(key):
            print(f"{item['name']:<24} {item['bytes']:>7} B  {item.get('updated', '')}")
        return

    files = sorted(GAMES.glob("*.html"))
    if args.only:
        files = [f for f in files if f.stem == args.only]
        if not files:
            sys.exit(f"no such page: {args.only}")
    if not files:
        sys.exit("games/ is empty")

    for path in files:
        name = path.stem
        if not NAME_RE.match(name):
            sys.exit(f"{path.name}: name must match {NAME_RE.pattern}")
        data = path.read_bytes()
        if len(data) > PAGE_MAX_BYTES:
            sys.exit(f"{path.name}: {len(data)} B is over the board's {PAGE_MAX_BYTES} B page cap")
        status, body = request("PUT", f"/api/pages/{name}", data, key)
        flag = "ok " if status == 200 else "ERR"
        print(f"[{flag}] {name:<20} {len(data):>6} B  {status} {body.strip()[:80]}")

    print("\nlive at " + ", ".join(f"{host()}/p/{p.stem}" for p in files))


if __name__ == "__main__":
    main()
