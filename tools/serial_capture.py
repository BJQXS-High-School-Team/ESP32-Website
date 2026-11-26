"""Capture the ESP32 boot/serial log for a few seconds (host-side check).

Usage: python tools/serial_capture.py COM5 [seconds] [--reset]
"""

from __future__ import annotations

import argparse
import sys
import time

import serial


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("port", nargs="?", default="COM5")
    parser.add_argument("seconds", nargs="?", type=float, default=8.0)
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--reset", action="store_true", help="pulse DTR/RTS to reset")
    args = parser.parse_args()

    with serial.Serial(args.port, args.baud, timeout=0.3) as link:
        if args.reset:
            link.setDTR(False)
            link.setRTS(True)
            time.sleep(0.12)
            link.setRTS(False)
            time.sleep(0.05)
        deadline = time.time() + args.seconds
        buffer = bytearray()
        while time.time() < deadline:
            chunk = link.read(4096)
            if chunk:
                buffer.extend(chunk)
                sys.stdout.write(chunk.decode("utf-8", "replace"))
                sys.stdout.flush()
    print(f"\n[serial] {len(buffer)} bytes captured")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
