"""The dual-band NANO's Wi-Fi chip never starts again on firmware that looks for its partition table anywhere but
0xc000, as ESPHome's published firmware does from ESP-Hosted 3 on. The Skyscope installs what its board carries by
itself, so no board may carry one. Run with python3 -m unittest discover -s tests."""

from pathlib import Path
import hashlib
import re
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from c5_table import table_offsets  # noqa: E402


def code(offset: int) -> bytes:
    """load_partitions()'s instructions as GCC writes them, for a table at `offset`."""
    def c_lui(reg, page):
        return 0x6001 | reg << 7 | (page & 31) << 2 | (page >> 5) << 12

    page = offset >> 12
    return struct.pack("<11H", c_lui(18, page), c_lui(15, page + 1), 0x9952, 0x6ABD, 0x6B15, 0xC04A, 0x9A3E,
                       0x8A93, 0xBEBA, 0x0B13, 0x0AAB)


class C5Firmware(unittest.TestCase):
    def test_reads_the_offset(self):
        for offset in (0x8000, 0xC000, 0x10000):
            self.assertEqual(table_offsets(b"\1\0" * 40 + code(offset) + b"\1\0" * 40), {offset})
        self.assertEqual(table_offsets(b"\1\0" * 200), set())

    def test_boards_carry_firmware_that_starts(self):
        seen = 0
        for board in sorted((ROOT / "boards").glob("*.yaml")):
            text = board.read_text()
            for path, sha in re.findall(r"path: (\S+esp32c5\S+\.bin)\s+sha256: (\w+)", text):
                image = (ROOT / path).read_bytes()
                self.assertEqual(hashlib.sha256(image).hexdigest(), sha, board.name)
                self.assertEqual(table_offsets(image), {0xC000}, f"{board.name}: {path}")
                seen += 1
        self.assertGreater(seen, 0)


if __name__ == "__main__":
    unittest.main()
