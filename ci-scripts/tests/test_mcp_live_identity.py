"""The build identity's file digest, as the macOS build computes it for signed images."""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_live  # noqa: E402

CODE = b"\x90" * 64


def image(signature: bytes, linkedit_size: int = 4096) -> bytes:
    """A thin 64-bit Mach-O image: header, __LINKEDIT and LC_CODE_SIGNATURE, code, signature."""
    linkedit = struct.pack(
        "<II16sQQQQIIII", 0x19, 72, b"__LINKEDIT", 0, linkedit_size, 0, linkedit_size, 1, 1, 0, 0
    )
    commands_size = len(linkedit) + 16
    header_size = 32 + commands_size
    begin = header_size + len(CODE)
    signing = struct.pack("<IIII", 0x1D, 16, begin, len(signature))
    header = struct.pack("<IiiIIIII", 0xFEEDFACF, 0, 0, 2, 2, commands_size, 0, 0)
    return header + linkedit + signing + CODE + signature


class IdentitySha256Test(unittest.TestCase):
    def digest(self, data: bytes, platform: str = "darwin") -> str:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "image"
            path.write_bytes(data)
            with mock.patch.object(mcp_live.sys, "platform", platform):
                return mcp_live.identity_sha256(path)

    def test_a_signature_and_its_sizes_do_not_change_the_digest(self):
        first = self.digest(image(b"A" * 32, linkedit_size=4096))
        second = self.digest(image(b"B" * 48, linkedit_size=8192))
        self.assertEqual(first, second)

    def test_the_signed_code_is_hashed(self):
        changed = image(b"A" * 32).replace(CODE, b"\x91" * 64)
        self.assertNotEqual(self.digest(image(b"A" * 32)), self.digest(changed))

    def test_other_files_and_other_platforms_are_hashed_whole(self):
        for data, platform in ((b"not a Mach-O image", "darwin"), (image(b"A" * 32), "linux")):
            with self.subTest(platform=platform):
                self.assertEqual(self.digest(data, platform), hashlib.sha256(data).hexdigest())

    def test_a_malformed_image_is_hashed_whole(self):
        data = image(b"A" * 32)[:40]
        self.assertEqual(self.digest(data), hashlib.sha256(data).hexdigest())


if __name__ == "__main__":
    unittest.main()
