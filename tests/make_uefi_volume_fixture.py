#!/usr/bin/env python3
"""Deterministic GPT wire fixture. Its FAT32 marker is not a filesystem."""
import struct
import sys
import uuid
import zlib
from pathlib import Path

sector = 512
sectors = 128
raw = bytearray(sector * sectors)
entry = bytearray(sector)
entry[:16] = uuid.UUID('c12a7328-f81f-11d2-ba4b-00a0c93ec93b').bytes_le
entry[16:32] = uuid.UUID('fe00b9a2-7b6f-4aad-8b10-a81a1b05ecaa').bytes_le
struct.pack_into('<QQ', entry, 32, 8, 63)
raw[510:512] = b'\x55\xaa'
struct.pack_into('<B3xB3xII', raw, 446, 0, 0xee, 1, sectors - 1)
for own, other, table in [(1, sectors-1, 2), (sectors-1, 1, sectors-2)]:
    at = own * sector
    raw[table*sector:(table+1)*sector] = entry
    struct.pack_into('<8sIIIIQQQQ16sQIII', raw, at, b'EFI PART', 0x10000,
                     92, 0, 0, own, other, 8, sectors-3,
                     uuid.UUID('db3a3b54-7f6a-4fdb-85ee-8f81b1b8decf').bytes_le,
                     table, 4, 128, zlib.crc32(entry))
    struct.pack_into('<I', raw, at+16, zlib.crc32(raw[at:at+92]))
start = 8*sector
raw[start+82:start+90] = b'FAT32   '
raw[start+510:start+512] = b'\x55\xaa'
Path(sys.argv[1]).write_bytes(raw)
