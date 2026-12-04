#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package the freestanding test's .text bytes into a minimal PE EFI image."""
from pathlib import Path
import struct
import sys

text = Path(sys.argv[1]).read_bytes()
if not 0 < len(text) <= 512:
    raise ValueError("fixture must fit one raw .text sector")
image = bytearray(2048)
image[:2] = b"MZ"
struct.pack_into("<I", image, 0x3c, 0x80)
struct.pack_into("<4sHHIIIHH", image, 0x80, b"PE\0\0",
                 0x8664, 3, 0, 0, 0, 240, 0x22)
p = 0x98
struct.pack_into("<H", image, p, 0x20b)
struct.pack_into("<I", image, p + 4, 512)
struct.pack_into("<IIQII", image, p + 16, 0x1000, 0x1000, 0x500000, 4096, 512)
struct.pack_into("<II", image, p + 56, 16384, 512)
struct.pack_into("<H", image, p + 68, 10)
struct.pack_into("<I", image, p + 108, 16)
struct.pack_into("<8sIIIIIIHHI", image, p + 240, b".text", len(text),
                 0x1000, 512, 512, 0, 0, 0, 0, 0x60000020)
struct.pack_into("<II", image, p + 112 + 5 * 8, 0x2000, 12)
struct.pack_into("<8sIIIIIIHHI", image, p + 280, b".reloc", 12,
                 0x2000, 512, 1024, 0, 0, 0, 0, 0x42000040)
struct.pack_into("<8sIIIIIIHHI", image, p + 320, b".data", 8,
                 0x3000, 512, 1536, 0, 0, 0, 0, 0xc0000040)
struct.pack_into("<IIHH", image, 1024, 0x3000, 12, 0xa000, 0)
struct.pack_into("<Q", image, 1536, 0x501000)
image[512:512 + len(text)] = text
Path(sys.argv[2]).write_bytes(image)
