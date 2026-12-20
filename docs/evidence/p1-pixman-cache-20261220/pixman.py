# SPDX-License-Identifier: GPL-3.0-or-later
"""Native Intel controls and original Ubuntu code bytes for a memory-only replay."""
import ctypes as C
import hashlib
from pathlib import Path
import platform
import struct
from collections import Counter

SHA = '73aa0daeedb7228754d798b194e2ff69c8b82a689b9aa4f1d8ab32a8763b0cc5'
SIZE = 710832
DATA = 0x50002000
PROCS = {'pixman_region32_contains_point': (0x63760, 0x116),
         'pixman_region32_contains_rectangle': (0x63430, 0x1c6)}


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def checked(path):
    require(path.is_file() and not path.is_symlink() and path.stat().st_size == SIZE,
            'unexpected Pixman file')
    raw = path.read_bytes()
    require(digest(raw) == SHA, 'unexpected Pixman SHA-256')
    return raw


def queries():
    # Canonical disjoint bands. y gaps prevent vertically identical adjacent bands.
    boxes = [(x, y, x + 17, y + 13) for y in range(-48, 96, 16) for x in range(-80, 80, 20)]
    for i in range(96):
        collection = [] if i % 16 == 0 else [(-50, -19, 50, 37)] if i % 4 == 1 else boxes
        x, y = ((i * 43) % 177) - 87, ((i * 47) % 159) - 53
        if i % 8 == 3:
            x, y = boxes[i % len(boxes)][:2]
        if i % 8 == 7:
            x, y = boxes[i % len(boxes)][2:]
        w, h = ((1, 1), (12, 4), (30, 30), (7, 7), (150, 88))[i % 5]
        for kind in (0, 1):
            yield kind, collection, (x, y, x+w, y+h)


def geometry(kind, boxes, q):
    x, y, x2, y2 = q
    if not kind:
        found = [b for b in boxes if b[0] <= x < b[2] and b[1] <= y < b[3]]
        require(len(found) <= 1, 'overlapping boxes')
        return int(bool(found)), found[0] if found else None
    covered = sum(max(0, min(b[2], x2)-max(b[0], x)) * max(0, min(b[3], y2)-max(b[1], y))
                  for b in boxes)
    return (0 if not covered else 1 if covered == (x2-x)*(y2-y) else 2), None


def make_data(boxes, q):
    extents = (min(a for a, _, _, _ in boxes), min(b for _, b, _, _ in boxes),
               max(c for _, _, c, _ in boxes), max(d for _, _, _, d in boxes)) if boxes else (0,)*4
    page = bytearray(b'\xaa'*4096)
    struct.pack_into('<4iQ', page, 0, *extents, 0 if len(boxes) == 1 else DATA+256)
    struct.pack_into('<4i', page, 64, *q)
    struct.pack_into('<QQ', page, 256, len(boxes), len(boxes))
    for j, b in enumerate(boxes):
        struct.pack_into('<4i', page, 272+16*j, *b)
    return page


def oracle(path):
    raw = checked(path)
    require(platform.machine() == 'x86_64' and C.sizeof(C.c_void_p) == 8, 'native AMD64 required')
    library = C.CDLL(str(path.resolve()))
    point, rectangle = [getattr(library, name) for name in PROCS]
    point.argtypes = [C.c_void_p, C.c_int32, C.c_int32, C.c_void_p]
    rectangle.argtypes = [C.c_void_p, C.c_void_p]
    point.restype = rectangle.restype = C.c_int
    code = raw[0x63000:0x64000]
    rows = bytearray()
    outputs = Counter()
    for kind, boxes, q in queries():
        page = make_data(boxes, q)
        buf = C.create_string_buffer(bytes(page), len(page))
        ptr = C.addressof(buf)
        if len(boxes) != 1:
            struct.pack_into('<Q', buf, 16, ptr+256)
        before = buf.raw
        answer = rectangle(ptr, ptr+64) if kind else point(ptr, q[0], q[1], ptr+128)
        expected, hit = geometry(kind, boxes, q)
        output = struct.pack('<4i', *hit) if hit else b'\xaa'*16
        require(answer == expected and buf.raw == before[:128]+output+before[144:],
                'unexpected native return or write')
        outputs[('rectangle' if kind else 'point')+'_'+str(answer)] += 1
        rows.extend(struct.pack('<II', kind, answer)+output+page)
    require(len(outputs) == 5 and raw == checked(path), 'coverage or input change')
    stream = struct.pack('<I', sum(outputs.values()))+code+rows
    return stream, dict(inputs=sum(outputs.values()), results=dict(sorted(outputs.items())),
                        page_sha256=digest(code), oracle_stream_sha256=digest(stream),
                        functions={name: dict(offset=at, size=n, sha256=digest(raw[at:at+n]))
                                   for name, (at, n) in PROCS.items()})
