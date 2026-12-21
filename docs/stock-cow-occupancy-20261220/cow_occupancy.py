#!/usr/bin/env python3
"""Offline SKRCOW01 metadata occupancy only. No chunk payload I/O, block IDs or paths in output."""
import argparse
from dataclasses import dataclass
from hashlib import sha256
import json
import os
import stat
import struct
import sys

HEADER = 192
MAP_HEADER = 64
SMALL = HEADER + 2 * MAP_HEADER
CHUNK = 65536
MIB = 1024 * 1024
MAX_IMAGE = 8 * 1024 * MIB
MAX_LIMIT = 1024 * MIB
# SHA-256 of exactly 192 header bytes from the known empty 3 GiB / 128 MiB fixture.
PIN = "a08b8c354afa814c5cad2ec267e3f657ef74a4c5db6d2ab65e06a2921c5665b0"


def require(ok):
    if not ok:
        raise ValueError("metadata rejected")


def align(n):
    return (n + 4095) & ~4095


@dataclass(frozen=True)
class Layout:
    count: int
    slots: int
    map_bytes: int
    prefix_bytes: int

    @property
    def total_bytes(self):
        return self.prefix_bytes + self.slots * CHUNK


def layout(header, expected=PIN):
    require(len(header) == HEADER and sha256(header).hexdigest() == expected)
    require(header[:8] == b"SKRCOW01" and sha256(header[:160]).digest() == header[160:])
    require(struct.unpack_from("<4I", header, 8) == (1, HEADER, CHUNK, 0))
    require(not any(header[136:160]))
    logical, count, limit, slots, size, offset = struct.unpack_from("<6Q", header, 24)
    require(0 < logical <= MAX_IMAGE and logical % 512 == 0)
    require(count == (logical + CHUNK - 1) // CHUNK)
    require(MIB <= limit <= MAX_LIMIT and limit % MIB == 0)
    require(size == align(MAP_HEADER + count * 4))
    require(offset == align(HEADER + 2 * size))
    require(offset < limit and slots == (limit - offset) // CHUNK and slots > 0)
    return Layout(count, slots, size, offset)


def candidate(record, geometry):
    """The first 64 bytes on their own do not certify a saved map."""
    if len(record) < MAP_HEADER or record[:8] != b"SKRMAP01":
        return None
    generation, used, count = struct.unpack_from("<3Q", record, 8)
    if not generation or count != geometry.count or used > min(count, geometry.slots):
        return None
    return generation, used


def valid(record, geometry):
    pair = candidate(record, geometry)
    if pair is None or len(record) != geometry.map_bytes:
        return None
    # The digest field is treated as 32 zero bytes during hashing.
    if sha256(record[:32] + bytes(32) + record[64:]).digest() != record[32:64]:
        return None
    end = MAP_HEADER + geometry.count * 4
    if any(record[end:]):
        return None
    _, used = pair
    seen = bytearray(used + 1)
    found = 0
    for (v,) in struct.iter_unpack("<I", record[MAP_HEADER:end]):
        if not v:
            continue
        if v > used or seen[v]:
            return None
        seen[v] = 1
        found += 1
    return pair if found == used else None


def inspect(data, expected=PIN):
    geometry = layout(data[:HEADER], expected)
    short = len(data) == SMALL
    require(short or len(data) == geometry.prefix_bytes)
    width = MAP_HEADER if short else geometry.map_bytes
    if not short:
        require(not any(data[HEADER + 2 * width:]))
    copies = []
    for index in range(2):
        at = HEADER + index * width
        record = data[at:at + width]
        pair = (candidate if short else valid)(record, geometry)
        if pair is not None:
            copies.append((*pair, record))
    require(copies)
    copies.sort(key=lambda c: c[0])
    generation, used, record = copies[-1]
    result = {"slot_capacity": geometry.slots, "slot_bytes": CHUNK,
              "saved_slots": None, "lower_bound_if_continuous_writer": None}
    if short:
        # Even two agreeing headers cannot prove internal checksums or map integrity.
        tied = len(copies) == 2 and copies[0][0] == generation and copies[0][2] != record
        result.update(mode="unverified_headers", reported_generation=generation,
                      reported_slots=None if tied else used)
        return result
    if len(copies) == 2 and copies[0][0] == generation:
        require(copies[0][2] == record)
    consistent = all((g == 1 and n == 0) or (1 < g <= n + 1) for g, n, _ in copies)
    if len(copies) == 2 and copies[0][0] < generation:
        old_generation, old_used, previous = copies[0]
        # open_cow selects by generation. Only infer continuity if the older map
        # can be a prefix of this writer's strictly append-only allocation history.
        consistent = consistent and generation == old_generation + 1 and old_used < used
        for offset in range(MAP_HEADER, MAP_HEADER + geometry.count * 4, 4):
            old_value, = struct.unpack_from("<I", previous, offset)
            if old_value and struct.unpack_from("<I", record, offset)[0] != old_value:
                consistent = False
                break
    result.update(mode="validated_metadata", valid_copies=len(copies),
                  selected_generation=generation, saved_slots=used,
                  saved_slot_bytes=used * CHUNK, saved_slot_pct=round(100 * used / geometry.slots, 5),
                  lower_bound_if_continuous_writer=used if consistent else None)
    return result


def read_local(path, mode):
    """Bound the read in advance. Full-size inputs are accepted only in the empty fixture test."""
    require(mode in ("headers", "prefix", "empty_fixture"))
    before = os.lstat(path)
    require(stat.S_ISREG(before.st_mode))
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        initial = os.fstat(fd)
        require(stat.S_ISREG(initial.st_mode) and os.path.samestat(before, initial))
        if mode == "headers":
            require(initial.st_size == SMALL)
        elif mode == "prefix":
            require(initial.st_size == 405504)
        else:
            require(os.path.basename(path) == "new-stock.cow" and initial.st_size == 134164480)
        header = os.pread(fd, HEADER, 0)
        geometry = layout(header)
        sizes = {"headers": SMALL, "prefix": geometry.prefix_bytes, "empty_fixture": geometry.total_bytes}
        require(initial.st_size == sizes[mode])
        n = SMALL if mode == "headers" else geometry.prefix_bytes
        if mode == "empty_fixture":
            blank = bytes(MAP_HEADER)
            first = b"SKRMAP01" + struct.pack("<3Q", 1, 0, geometry.count)
            first += sha256(first + bytes(geometry.map_bytes - 32)).digest()
            require(os.pread(fd, MAP_HEADER, HEADER) == first)
            require(os.pread(fd, MAP_HEADER, HEADER + geometry.map_bytes) == blank)
        one = os.pread(fd, n, 0)
        two = os.pread(fd, n, 0)
        final = os.fstat(fd)
        require(len(one) == n and one == two and one[:HEADER] == header)
        require(os.path.samestat(initial, os.lstat(path)) and initial.st_size == final.st_size)
        require(initial.st_mtime_ns == final.st_mtime_ns and initial.st_ctime_ns == final.st_ctime_ns)
    finally:
        os.close(fd)
    result = inspect(one)
    if mode == "empty_fixture":
        require(result["selected_generation"] == 1 and result["saved_slots"] == 0
                and result["valid_copies"] == 1)
        packed = header + one[HEADER:HEADER+MAP_HEADER]
        second = HEADER + geometry.map_bytes
        packed += one[second:second+MAP_HEADER]
        return {"prefix": result, "headers": inspect(packed)}
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("headers", "prefix", "empty_fixture"))
    parser.add_argument("path")
    args = parser.parse_args()
    try:
        print(json.dumps(read_local(args.path, args.mode), sort_keys=True, indent=2))
    except (ValueError, KeyError, OSError, struct.error):
        print("Rejected metadata", file=sys.stderr)
        sys.exit(1)
