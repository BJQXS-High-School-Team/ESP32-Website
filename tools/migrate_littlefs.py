"""Grow the old S3 LittleFS volume offline. No serial access, no formatting.

Usage: python tools/migrate_littlefs.py old-flash.bin littlefs-11m5.bin
Requires littlefs-python==0.19.2. Input must be a full unencrypted 16 MiB dump.
"""
import argparse
from hashlib import md5, sha256
from pathlib import Path
import struct

from littlefs import LittleFS, UserContext

FLASH_SIZE = 0x1000000
BLOCK = 4096
OLD_START, OLD_SIZE = 0x820000, 0x700000
NEW_START, NEW_SIZE = 0x420000, 0xB80000
OLD_LAYOUT = {
    "nvs": (1, 2, 0x9000, 0x4000),
    "phy_init": (1, 1, 0xD000, 0x1000),
    "otadata": (1, 0, 0xE000, 0x2000),
    "app0": (0, 16, 0x20000, 0x400000),
    "app1": (0, 17, 0x420000, 0x400000),
    "littlefs": (1, 130, OLD_START, OLD_SIZE),
    "coredump": (1, 3, 0xF20000, 0x60000),
}


def partitions(table):
    result = {}
    for i in range(0, 3072, 32):
        record = table[i:i+32]
        if record.startswith(b"\xeb\xeb"):
            if record[16:] != md5(table[:i]).digest():
                raise ValueError("partition table checksum mismatch")
            return result
        magic, kind, subtype, offset, size, label, flags = struct.unpack("<HBBII16sI", record)
        name = label.rstrip(b"\0").decode("ascii")
        if magic != 0x50AA or flags or name in result:
            raise ValueError("invalid or encrypted partition table")
        result[name] = kind, subtype, offset, size
    raise ValueError("missing partition table checksum")


def mount(ctx, size, version=0):
    # Constructor auto-mount formats on failure. Explicit mount must fail closed.
    fs = LittleFS(ctx, mount=False, block_size=BLOCK, block_count=size // BLOCK,
                  prog_size=256, read_size=256, cache_size=512, disk_version=version)
    fs.mount()
    stat = fs.fs_stat()
    if stat.block_count != size // BLOCK or stat.block_size != BLOCK:
        raise ValueError("unexpected filesystem geometry")
    return fs


def manifest(fs):
    entries = {}
    for path, dirs, files in fs.walk("/"):
        entries[path] = None
        for name in files:
            key = path.rstrip("/") + "/" + name
            with fs.open(key, "rb") as handle:
                entries[key] = sha256(handle.read()).digest()
    return entries


def migrate(dump):
    if len(dump) != FLASH_SIZE or partitions(dump[0x8000:0x9000]) != OLD_LAYOUT:
        raise ValueError("expected old 16 MiB A/B layout")
    data = bytearray(b"\xff") * NEW_SIZE
    data[:OLD_SIZE] = dump[OLD_START:OLD_START + OLD_SIZE]
    ctx = UserContext(buffer=data)
    fs = mount(ctx, OLD_SIZE)
    version = fs.fs_stat().disk_version
    before = manifest(fs)
    fs.unmount()
    # Retain the original on-disk format even with a newer host library.
    fs = mount(ctx, OLD_SIZE, version)
    fs.fs_grow(NEW_SIZE // BLOCK)
    fs.unmount()
    check = mount(UserContext(buffer=bytearray(data)), NEW_SIZE, version)
    if check.fs_stat().disk_version != version or manifest(check) != before:
        raise ValueError("filesystem verification failed")
    check.unmount()
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("backup", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.backup.stat().st_size != FLASH_SIZE:
        parser.error("expected a 16 MiB backup")
    image = migrate(args.backup.read_bytes())
    with args.output.open("xb") as handle:
        handle.write(image)
    if args.output.read_bytes() != image:
        raise IOError("output read-back mismatch")
    print(f"Verified LittleFS: {len(image)} bytes at {NEW_START:#x}, SHA256 {sha256(image).hexdigest()}")


if __name__ == "__main__":
    main()
