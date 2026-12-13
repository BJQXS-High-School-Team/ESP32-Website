"""Run with python -m unittest tools.test_migrate_littlefs (littlefs-python 0.19.2)."""
import struct
import unittest
from hashlib import md5, sha256

from littlefs import LittleFS, UserContext, errors

from tools.migrate_littlefs import (BLOCK, FLASH_SIZE, NEW_SIZE, OLD_LAYOUT, OLD_SIZE,
                                    OLD_START, migrate, mount)


def old_dump():
    data = bytearray(b"\xff") * FLASH_SIZE
    table = b"".join(struct.pack("<HBBII16sI", 0x50AA, *values, name.encode(), 0)
                     for name, values in OLD_LAYOUT.items())
    table += b"\xeb\xeb" + b"\xff" * 14 + md5(table).digest()
    data[0x8000:0x8000 + len(table)] = table
    return data


class MigrationTests(unittest.TestCase):
    def test_growth(self):
        for version in (0x20000, 0x20001):
            with self.subTest(version=version):
                data = old_dump()
                ctx = UserContext(buffer=bytearray(b"\xff") * OLD_SIZE)
                fs = LittleFS(ctx, mount=False, block_size=BLOCK, block_count=OLD_SIZE // BLOCK,
                              prog_size=256, read_size=256, cache_size=512, disk_version=version)
                fs.format()
                fs.mount()
                fs.mkdir("/project")
                fs.mkdir("/empty")
                content = bytes(range(256)) * 8192
                with fs.open("/project/data.bin", "wb") as output:
                    output.write(content)
                fs.unmount()
                data[OLD_START:OLD_START + OLD_SIZE] = ctx.buffer
                digest = sha256(data).digest()
                image = migrate(data)
                self.assertEqual(sha256(data).digest(), digest)
                self.assertEqual(len(image), NEW_SIZE)
                grown = mount(UserContext(buffer=image), NEW_SIZE, version)
                self.assertEqual(grown.fs_stat().disk_version, version)
                self.assertEqual(grown.listdir("/empty"), [])
                with grown.open("/extra", "wb") as extra:
                    extra.write(b"x" * (6 * 1024 * 1024))
                with grown.open("/project/data.bin", "rb") as restored:
                    self.assertEqual(restored.read(), content)
                grown.unmount()

    def test_fail_closed(self):
        data = old_dump()
        with self.assertRaises(errors.LittleFSError):
            migrate(data)
        data[0x8004] ^= 1
        with self.assertRaisesRegex(ValueError, "checksum"):
            migrate(data)
        with self.assertRaises(ValueError):
            migrate(data[:4096])
