"""Build a synthetic TLS ClientHello (with a GREASE value) for host tests."""

from __future__ import annotations

import struct
from pathlib import Path

GREASE = 0x0A0A

SNI = b"www.iflytek.com"
CIPHERS = [GREASE, 0x1301, 0x1302, 0xC02F]
CURVES = [GREASE, 29, 23]


def ext(kind: int, body: bytes) -> bytes:
    return struct.pack("!HH", kind, len(body)) + body


def build() -> bytes:
    sni_body = struct.pack("!H", len(SNI) + 3) + b"\x00" + struct.pack("!H", len(SNI)) + SNI
    groups = struct.pack("!H", len(CURVES) * 2) + b"".join(struct.pack("!H", c) for c in CURVES)
    point_formats = b"\x01\x00"
    alpn = struct.pack("!H", 2 + 2 + 8) + b"\x02h2" + b"\x08http/1.1"
    sigalgs = struct.pack("!H", 2) + struct.pack("!H", 0x0403)

    exts = b"".join(
        [
            ext(GREASE, b"\x00"),
            ext(0x0000, sni_body),
            ext(0x000A, groups),
            ext(0x000B, point_formats),
            ext(0x0010, alpn),
            ext(0x000D, sigalgs),
        ]
    )

    body = struct.pack("!H", 0x0303) + bytes(range(32))
    body += b"\x20" + bytes(range(0x20, 0x40))  # 32-byte session id
    body += struct.pack("!H", len(CIPHERS) * 2) + b"".join(struct.pack("!H", c) for c in CIPHERS)
    body += b"\x01\x00"  # null compression
    body += struct.pack("!H", len(exts)) + exts

    return b"\x01" + struct.pack("!I", len(body))[1:] + body


if __name__ == "__main__":
    out = Path(__file__).with_name("hello.bin")
    out.write_bytes(build())
    print(f"wrote {out} ({len(build())} bytes)")
