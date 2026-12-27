#!/usr/bin/env python3
"""Where an ESP32-C5's ESP-Hosted firmware looks for the chip's partition table.

    tools/c5_table.py <firmware.bin> [<offset it must be>]

The table's place is built into the firmware, and one that looks in the wrong place never starts: the board has no
Wi-Fi then, and only a serial line to the C5 brings it back. Waveshare's dual-band NANO has it at 0xc000; the
firmware ESPHome publishes from ESP-Hosted 3 on looks at 0x8000. The image does not say so anywhere, so this reads it
from the code: ESP-IDF's load_partitions() loads the table's start and end (one 4 KB sector on) with two `c.lui`
one after the other, just before the marks of a table's entries (0x50aa) and of its checksum (0xebeb). Exits 1 when
the offset is another, or cannot be told.
"""
import struct
import sys


def upper(word):
    """The register and value of a `c.lui`, or None."""
    if word & 0xE003 != 0x6001 or (word >> 7) & 31 in (0, 2):
        return None
    value = (word >> 2 & 31) | (word >> 7 & 32)
    return (word >> 7 & 31, value << 12) if value and value < 32 else None


def table_offsets(image):
    """Every offset the image's code reads a partition table at."""
    words = struct.unpack(f"<{len(image) // 2}H", image[: len(image) // 2 * 2])
    found = set()
    for i in range(len(words) - 24):
        start, end = upper(words[i]), upper(words[i + 1])
        if not start or not end or start[0] == end[0] or end[1] != start[1] + 0x1000:
            continue
        near = words[i + 2 : i + 24]
        # addi rd, rd, -1045 (0xf000 - 1045 = 0xebeb) and addi rd, rd, 170 (0x5000 + 170 = 0x50aa)
        marks = {near[k + 1] >> 4 for k in range(len(near) - 1) if near[k] & 0x707F == 0x0013}
        if {0xBEB, 0x0AA} <= marks:
            found.add(start[1])
    return found


def main():
    with open(sys.argv[1], "rb") as f:
        found = table_offsets(f.read())
    if len(found) != 1:
        print(f"{sys.argv[1]}: cannot tell where it looks for the partition table ({sorted(map(hex, found))})")
        return 1
    offset = found.pop()
    print(f"{sys.argv[1]}: looks for the partition table at {offset:#x}")
    return int(len(sys.argv) > 2 and offset != int(sys.argv[2], 0))


if __name__ == "__main__":
    sys.exit(main())
