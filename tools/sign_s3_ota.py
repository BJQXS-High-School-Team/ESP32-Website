#!/usr/bin/env python3
"""为 ESP32-S3 A/B OTA 镜像生成设备可验证的 P-256 签名。"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import struct
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import Prehashed


APP_DESC_OFFSET = 0x20
APP_DESC_MAGIC = 0xABCD5432
PROJECT_OFFSET = APP_DESC_OFFSET + 48
PROJECT_SIZE = 32


def project_name(image: bytes) -> str:
    if len(image) < PROJECT_OFFSET + PROJECT_SIZE:
        raise ValueError("镜像太小，找不到 ESP app descriptor")
    magic, = struct.unpack_from("<I", image, APP_DESC_OFFSET)
    if magic != APP_DESC_MAGIC:
        raise ValueError("不是有效的 ESP app descriptor")
    raw = image[PROJECT_OFFSET:PROJECT_OFFSET + PROJECT_SIZE]
    return raw.split(b"\0", 1)[0].decode("utf-8", "strict")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path, help="website_s3_ab.bin")
    parser.add_argument("--key", required=True, type=Path, help="用户自己的 P-256 PEM 私钥")
    parser.add_argument("--output", required=True, type=Path, help="签名 JSON 输出路径")
    args = parser.parse_args()

    image = args.image.read_bytes()
    name = project_name(image)
    if name != "website_s3_ab":
        raise SystemExit(f"拒绝签名项目 {name!r}；OTA 只接受 website_s3_ab")

    key = serialization.load_pem_private_key(args.key.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or key.curve.name != "secp256r1":
        raise SystemExit("私钥必须是 P-256 (secp256r1) EC 私钥")

    digest = hashlib.sha256(image).digest()
    signature = key.sign(digest, ec.ECDSA(Prehashed(hashes.SHA256())))
    document = {
        "sha256": base64.b64encode(digest).decode("ascii"),
        "signature": base64.b64encode(signature).decode("ascii"),
    }
    encoded = (json.dumps(document, separators=(",", ":")) + "\n").encode("ascii")
    if len(encoded) >= 1024:
        raise SystemExit("签名 JSON 超过设备请求头限制")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(encoded)
    print(f"signed {args.image.name}: {len(image)} bytes, project={name}, output={args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
