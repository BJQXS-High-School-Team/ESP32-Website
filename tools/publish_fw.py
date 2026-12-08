"""Build a firmware image and publish it to the relay host.

The board upgrades itself from https://esp32.zuoqirun.top/api/fw/latest?env=<env>,
so this script is the "build side" of that loop:

    python tools/publish_fw.py                 # both envs, rebuild first
    python tools/publish_fw.py --env napt      # only the NAPT firmware
    python tools/publish_fw.py --no-build      # upload what is already there
    python tools/publish_fw.py --env napt --promote-only 20261202-89be7f2-napt
                                               # just move the "latest" pointer

The image that goes over the wire is the *app* image
(.pio/build/<env>/firmware.bin, about 1.3 MB), never a merged 8 MB flash dump:
the board's OTA slot is 4 MiB (partitions_ota.csv: app0 at 0x20000, app1 at
0x420000, 0x400000 each) and Update.begin() refuses anything bigger.

The relay host key is read from include/Secrets.h (SECRET_BOARD_KEY); override
with the ESP32_BOARD_KEY environment variable. The host itself defaults to
https://esp32.zuoqirun.top and can be overridden with ESP32_RELAY_HOST.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
SECRETS = ROOT / "include" / "Secrets.h"
DEFAULT_HOST = "https://esp32.zuoqirun.top"
SLOT_BYTES = 4 * 1024 * 1024  # app0/app1 in partitions_ota.csv, 0x400000 each

# The relay speaks in short env names; PlatformIO needs the full ones.
PIO_ENV = {"napt": "esp32-s3-napt", "n16r8": "esp32-s3-n16r8"}


def relay_host() -> str:
    return os.environ.get("ESP32_RELAY_HOST", DEFAULT_HOST).rstrip("/")


def board_key() -> str:
    key = os.environ.get("ESP32_BOARD_KEY")
    if key:
        return key.strip()
    if SECRETS.exists():
        text = SECRETS.read_text(encoding="utf-8", errors="replace")
        m = re.search(r'#define\s+SECRET_BOARD_KEY\s+"([^"]+)"', text)
        if m:
            return m.group(1).strip()
    sys.exit("no board key: set ESP32_BOARD_KEY or SECRET_BOARD_KEY in include/Secrets.h")


def git_short() -> str:
    try:
        out = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=ROOT, capture_output=True, text=True, check=True,
        )
        return out.stdout.strip() or "nogit"
    except Exception:
        return "nogit"


def pio_exe() -> str:
    local = pathlib.Path.home() / ".platformio" / "penv" / "Scripts" / "pio.exe"
    if local.exists():
        return str(local)
    return "pio"


def build(env: str) -> pathlib.Path:
    print(f"[build] {env} ...")
    started = time.time()
    proc = subprocess.run([pio_exe(), "run", "-e", PIO_ENV[env]], cwd=ROOT, text=True,
                          capture_output=True)
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout[-4000:] + proc.stderr[-2000:])
        sys.exit(f"[build] {env} failed")
    image = ROOT / ".pio" / "build" / PIO_ENV[env] / "firmware.bin"
    if not image.exists():
        sys.exit(f"[build] {env}: no image at {image}")
    print(f"[build] {env}: {image.stat().st_size} B in {time.time() - started:.1f}s")
    return image


def image_for(env: str, do_build: bool) -> pathlib.Path:
    image = ROOT / ".pio" / "build" / PIO_ENV[env] / "firmware.bin"
    if do_build or not image.exists():
        return build(env)
    print(f"[publish] {env}: reusing {image} ({image.stat().st_size} B)")
    return image


def post(url: str, data: bytes, key: str, headers: dict[str, str]) -> tuple[int, dict]:
    req = urllib.request.Request(url, data=data, method="POST")
    req.add_header("X-Board-Key", key)
    req.add_header("Content-Type", "application/octet-stream")
    for name, value in headers.items():
        req.add_header(name, value)
    try:
        with urllib.request.urlopen(req, timeout=300) as resp:
            body = resp.read()
            return resp.status, json.loads(body.decode("utf-8") or "{}")
    except urllib.error.HTTPError as err:
        raw = err.read()
        try:
            payload = json.loads(raw.decode("utf-8") or "{}")
        except Exception:
            payload = {"raw": raw.decode("utf-8", "replace")}
        return err.code, payload


def publish(env: str, image: pathlib.Path, version: str, key: str) -> None:
    data = image.read_bytes()
    if len(data) > SLOT_BYTES:
        sys.exit(f"[publish] {env}: {len(data)} B does not fit a {SLOT_BYTES} B slot")
    digest = hashlib.sha256(data).hexdigest()
    version = version.replace("<env>", env)
    print(f"[publish] {env}: {version} · {len(data)} B · sha256 {digest[:16]}…")
    status, payload = post(
        f"{relay_host()}/api/fw/publish", data, key,
        {"X-Fw-Env": env, "X-Fw-Version": version},
    )
    print(f"[publish] {env}: {status} {json.dumps(payload, ensure_ascii=False)}")
    if status != 200 or not payload.get("ok"):
        sys.exit(f"[publish] {env}: relay refused the image")


def promote(env: str, version: str, key: str) -> None:
    body = json.dumps({"env": env, "version": version}).encode("utf-8")
    req = urllib.request.Request(f"{relay_host()}/api/fw/latest", data=body, method="POST")
    req.add_header("X-Board-Key", key)
    req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            print(f"[promote] {env} -> {version}: {resp.status} "
                  f"{resp.read().decode('utf-8', 'replace')}")
    except urllib.error.HTTPError as err:
        sys.exit(f"[promote] {env} -> {version}: {err.code} "
                 f"{err.read().decode('utf-8', 'replace')}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Build and publish ESP32 firmware")
    parser.add_argument("--env", default="both", choices=["napt", "n16r8", "both"])
    parser.add_argument("--no-build", action="store_true", help="upload existing images")
    parser.add_argument("--version", default=None,
                        help="override the version string (default <date>-<hash>-<env>)")
    parser.add_argument("--promote-only", default=None, metavar="VERSION",
                        help="only move the latest pointer to an existing version")
    args = parser.parse_args()

    key = board_key()
    if args.promote_only:
        envs = ["napt", "n16r8"] if args.env == "both" else [args.env]
        for env in envs:
            promote(env, args.promote_only, key)
        return

    envs = ["napt", "n16r8"] if args.env == "both" else [args.env]
    stamp = time.strftime("%Y%m%d")
    base = args.version or f"{stamp}-{git_short()}-<env>"
    for env in envs:
        image = image_for(env, not args.no_build)
        publish(env, image, base, key)
    print("\nboard side: POST /api/ota/pull, or the /ota page button")


if __name__ == "__main__":
    main()
