#!/usr/bin/env python3
"""Independent consumer and negative fixtures for the frozen compressed backend.

Uses its own container encoder and expected byte arrays. No production packer,
private structs, production source edits, guest boot, or physical hardware.
"""
import argparse
import ctypes as C
import ctypes.util
import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys
import time
import traceback

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--library', type=Path, required=True)
parser.add_argument('--artifacts', type=Path, required=True,
                    help='new directory for generated files and result.json')
parser.add_argument('--source-root', type=Path, required=True)
parser.add_argument('--io-faults', type=Path,
                    default=Path(__file__).with_name('replay_compressed_disk_faults.c'))
ARGS = parser.parse_args()
SOURCE_FILES = ['tools/linux/replay_compressed_disk.c',
                'tools/linux/replay_compressed_disk.h',
                'tools/linux/replay_disk_file.h', 'source/linux_direct_sha256.h']
SOURCE_MANIFEST = {name: hashlib.sha256((ARGS.source_root / name).read_bytes()).hexdigest()
                   for name in SOURCE_FILES}
CHUNK, HEADER, ENTRY, MIB = 65536, 160, 48, 1024**2
MAX64 = 2**64 - 1
CASES = []
ROOT = ARGS.artifacts.resolve()
ROOT.mkdir(exist_ok=False, parents=True)
LIBRARY = ARGS.library.resolve()
LIB = C.CDLL(str(LIBRARY), use_errno=True)
Z = C.CDLL(ctypes.util.find_library('zstd'))


class Info(C.Structure):
    _fields_ = [(name, C.c_uint64) for name in (
        'logical_bytes', 'compressed_bytes', 'overlay_bytes', 'overlay_limit',
        'dirty_chunks', 'slot_count', 'generation')]
    _fields_ += [('memory_bytes', C.c_size_t), ('original_sha256', C.c_ubyte * 32),
                ('base_header_sha256', C.c_ubyte * 32)]


def signature(name, restype, *args):
    function = getattr(LIB, name)
    function.restype, function.argtypes = restype, list(args)
    return function


OPEN = signature('replay_compressed_disk_open', C.c_void_p,
                 C.c_char_p, C.c_char_p, C.c_uint64,
                 C.POINTER(C.c_uint64), C.POINTER(C.c_int))
READ = signature('replay_compressed_disk_read', C.c_size_t,
                 C.c_void_p, C.c_uint64, C.c_void_p, C.c_size_t)
WRITE = signature('replay_compressed_disk_write', C.c_size_t,
                  C.c_void_p, C.c_uint64, C.c_void_p, C.c_size_t)
FLUSH = signature('replay_compressed_disk_flush', C.c_int, C.c_void_p)
CLOSE = signature('replay_compressed_disk_close', C.c_int, C.c_void_p)
INFO = signature('replay_compressed_disk_info', None, C.c_void_p, C.POINTER(Info))
INJECT = signature('review_fault_set', None, C.c_uint, C.c_int,
                   C.c_uint64, C.c_uint64, C.c_uint64, C.c_uint)
CLEAR = signature('review_fault_clear', None)
HITS = signature('review_fault_calls', C.c_uint)
FRAME = signature('review_frame_metadata', C.c_int,
                  C.c_void_p, C.c_size_t, C.POINTER(C.c_uint64))
Z.ZSTD_compressBound.argtypes = [C.c_size_t]
Z.ZSTD_compressBound.restype = C.c_size_t
Z.ZSTD_compress.argtypes = [C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t, C.c_int]
Z.ZSTD_compress.restype = C.c_size_t
Z.ZSTD_isError.argtypes, Z.ZSTD_isError.restype = [C.c_size_t], C.c_uint
Z.ZSTD_versionString.restype = C.c_char_p
Z.ZSTD_createCCtx.restype = C.c_void_p
Z.ZSTD_freeCCtx.argtypes = [C.c_void_p]
Z.ZSTD_CCtx_setParameter.argtypes = [C.c_void_p, C.c_int, C.c_int]
Z.ZSTD_CCtx_setParameter.restype = C.c_size_t
Z.ZSTD_compress2.argtypes = [C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p, C.c_size_t]
Z.ZSTD_compress2.restype = C.c_size_t


def sha(data):
    return hashlib.sha256(data).digest()


def compress(raw, unknown_size=False):
    buf = C.create_string_buffer(Z.ZSTD_compressBound(len(raw)))
    if unknown_size:
        ctx = Z.ZSTD_createCCtx()
        assert ctx
        try:
            assert not Z.ZSTD_isError(Z.ZSTD_CCtx_setParameter(ctx, 200, 0))
            n = Z.ZSTD_compress2(ctx, buf, len(buf), raw, len(raw))
        finally:
            Z.ZSTD_freeCCtx(ctx)
    else:
        n = Z.ZSTD_compress(buf, len(buf), raw, len(raw), 3)
    assert not Z.ZSTD_isError(n)
    return buf.raw[:n]


def metadata(frame):
    out = (C.c_uint64 * 5)()
    assert FRAME(frame, len(frame), out), 'fixture must have a parseable Zstd frame header'
    return list(out)


def container(chunks, frames=None, hashes=None, claimed=None):
    """Independent format encoder; zero chunks are omitted canonically."""
    frames, hashes = frames or {}, hashes or {}
    index = bytearray(ENTRY * len(chunks))
    payload = bytearray()
    for i, raw in enumerate(chunks):
        if i not in frames and raw == bytes(len(raw)):
            offset, frame = 0, b''
        else:
            frame = frames.get(i)
            if frame is None:
                frame = compress(raw)
            offset = HEADER + len(index) + len(payload)
        struct.pack_into('<QII32s', index, ENTRY * i,
                         offset, len(frame), len(raw), hashes.get(i, sha(raw)))
        payload += frame
    head = bytearray(HEADER)
    struct.pack_into('<8sIIIIQQQQQ32s32s', head, 0, b'SKRZBLK1', 1, HEADER,
                     CHUNK, 0, sum(map(len, chunks)), len(chunks), len(index),
                     HEADER + len(index), HEADER + len(index) + len(payload),
                     claimed or sha(b''.join(chunks)), sha(index))
    head[128:] = sha(head[:128])
    return head + index + payload


def rehash(blob, count=None):
    count = count if count is not None else struct.unpack_from('<Q', blob, 32)[0]
    blob[96:128] = sha(blob[HEADER:HEADER + count * ENTRY])
    blob[128:160] = sha(blob[:128])
    return blob


def save(directory, name, data):
    path = directory / name
    path.write_bytes(data)
    return path


class Disk:
    def __init__(self, base, cow=None, limit=0, expect=True):
        self.size, self.fd = C.c_uint64(0x5151), C.c_int(-999)
        C.set_errno(0)
        self.ptr = OPEN(os.fsencode(base), None if cow is None else os.fsencode(cow),
                        limit, C.byref(self.size), C.byref(self.fd))
        self.error = C.get_errno()
        if expect:
            assert self.ptr, f'open refused errno={self.error}'
        else:
            if self.ptr:
                CLOSE(self.ptr)
            assert not self.ptr, 'malformed/unsafe image accepted'
            assert self.size.value == 0x5151 and self.fd.value == -999

    def info(self):
        info = Info()
        INFO(self.ptr, C.byref(info))
        return info

    def read(self, offset, length):
        buf = C.create_string_buffer(b'\xa5' * length, max(1, length))
        count = READ(self.ptr, offset, buf, length)
        return count, buf.raw[:length]

    def write(self, offset, raw):
        return WRITE(self.ptr, offset, raw, len(raw))

    def close(self):
        if self.ptr:
            assert CLOSE(self.ptr)
            self.ptr = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        CLEAR()
        self.close()


def case(name, function):
    directory = ROOT / name
    directory.mkdir()
    start = time.monotonic()
    try:
        detail = function(directory)
        result = dict(name=name, status='PASS', details=detail)
    except Exception as error:
        result = dict(name=name, status='FAIL', error=repr(error), traceback=traceback.format_exc())
    finally:
        CLEAR()
    result['seconds'] = time.monotonic() - start
    CASES.append(result)
    print(json.dumps(result), flush=True)


rng = random.Random(0x5352434F57)
A, B, TAIL = rng.randbytes(CHUNK), rng.randbytes(CHUNK), rng.randbytes(1536)
CHUNKS = [A, bytes(CHUNK), B, TAIL]
ORACLE = b''.join(CHUNKS)
VALID = container(CHUNKS)


def valid_reads(d):
    base = save(d, 'base.szb', VALID)
    with Disk(base) as disk:
        assert fcntl.fcntl(disk.fd.value, fcntl.F_GETFL) & os.O_ACCMODE == os.O_RDONLY
        for at, size in [(0, len(ORACLE)), (1, 123), (CHUNK-123, 389),
                         (2*CHUNK-17, CHUNK+42), (len(ORACLE)-1537, 1537),
                         (len(ORACLE), 0)]:
            got, data = disk.read(at, size)
            assert got == size and data == ORACLE[at:at+size]
        for at, size in [(MAX64, 17), (len(ORACLE)-1, 2), (len(ORACLE)+1, 0)]:
            got, data = disk.read(at, size)
            assert got == 0 and data == b'\xa5' * size
        assert disk.write(0, b'bad') == 0 and not FLUSH(disk.ptr)
        assert base.read_bytes() == VALID
        info = disk.info()
        return dict(logical_bytes=info.logical_bytes, memory_bytes=info.memory_bytes,
                    base_access='O_RDONLY', read_bounds_preserve_suffix=True)


case('valid-zero-tail-cross-chunk-and-readonly', valid_reads)


def invalid_container(d, mutant):
    base = save(d, 'bad.szb', mutant)
    before = sha(mutant)
    Disk(base, expect=False)
    assert sha(base.read_bytes()) == before


# Recompute enclosing digests so each structural condition is reached.
for name, offset, fmt, value in [
    ('version', 8, '<I', 2), ('header-size', 12, '<I', 159),
    ('chunk-size', 16, '<I', CHUNK*2), ('flags', 20, '<I', 1),
    ('zero-logical', 24, '<Q', 0), ('unsectorized', 24, '<Q', len(ORACLE)-1),
    ('logical-over-cap', 24, '<Q', 8*1024**3+512), ('logical-max64', 24, '<Q', MAX64),
    ('count-overflow', 32, '<Q', MAX64), ('index-overflow', 40, '<Q', MAX64),
    ('payload-overflow', 48, '<Q', MAX64), ('file-size-mismatch', 56, '<Q', len(VALID)+1),
    ('index-offset-overflow', HEADER, '<Q', MAX64),
    ('index-gap', HEADER, '<Q', HEADER+len(CHUNKS)*ENTRY+1),
    ('compressed-size-over-cap', HEADER+8, '<I', CHUNK+1025),
    ('decoded-size-mismatch', HEADER+12, '<I', CHUNK-1),
    ('zero-offset-nonzero', HEADER+ENTRY, '<Q', 1),
    ('last-decoded-size-mismatch', HEADER+3*ENTRY+12, '<I', 512),
]:
    blob = bytearray(VALID)
    struct.pack_into(fmt, blob, offset, value)
    rehash(blob, len(CHUNKS))
    case('invalid-'+name, lambda d, data=blob: invalid_container(d, data))

for name, mutate in [
    ('header-hash', lambda b: b.__setitem__(128, b[128]^1)),
    ('index-hash', lambda b: b.__setitem__(HEADER+16, b[HEADER+16]^1)),
    ('zero-decoded-hash', lambda b: (b.__setitem__(HEADER+ENTRY+16, 1), rehash(b))),
    ('truncated-header', lambda b: b.__delitem__(slice(12, None))),
    ('truncated-payload', lambda b: b.__delitem__(slice(-1, None))),
    ('extra-payload', lambda b: b.extend(b'x')),
]:
    blob = bytearray(VALID)
    mutate(blob)
    case('invalid-'+name, lambda d, data=blob: invalid_container(d, data))


def failed_frame(d, frame, expected_metadata=None, wrong_hash=False):
    blob = container([A, B], frames={1: frame},
                     hashes={1: bytes(32)} if wrong_hash else None)
    base = save(d, 'bad-frame.szb', blob)
    with Disk(base) as disk:
        assert disk.read(0, CHUNK) == (CHUNK, A)
        n, suffix = disk.read(CHUNK, CHUNK)
        assert n == 0 and suffix == b'\xa5' * CHUNK
        # A cache key must never remain attached to partially decoded B.
        assert disk.read(0, CHUNK) == (CHUNK, A)
        n, data = disk.read(CHUNK-17, 42)
        assert n == 17 and data == A[-17:] + b'\xa5' * 25
        assert disk.read(0, CHUNK) == (CHUNK, A)
    return dict(frame_metadata=expected_metadata,
                failed_read_suffix_untouched=True, cache_A_after_bad_B_exact=True)


frame_B = compress(B)
assert frame_B[4] & 32 and not frame_B[4] & 3
dict_frame = frame_B[:4] + bytes([frame_B[4] | 1, 42]) + frame_B[5:]
large_window = frame_B[:4] + bytes([frame_B[4] & ~32, 0x38]) + frame_B[5:]
dict_meta, window_meta = metadata(dict_frame), metadata(large_window)
assert dict_meta[0] == CHUNK and dict_meta[2] == 42
assert window_meta[:2] == [CHUNK, CHUNK*2]
unknown = compress(B, True)
unknown_meta = metadata(unknown)
assert unknown_meta[0] == MAX64
for name, frame, meta, bad_hash in [
    ('decoded-hash', frame_B, metadata(frame_B), True),
    ('concatenated', frame_B+compress(b'x'), metadata(frame_B), False),
    ('trailing-garbage', frame_B+b'x', metadata(frame_B), False),
    ('dictionary-id', dict_frame, dict_meta, False),
    ('oversized-window', large_window, window_meta, False),
    ('unknown-size', unknown, unknown_meta, False),
    ('wrong-content-size', compress(B[:-1]), metadata(compress(B[:-1])), False),
    ('skippable', struct.pack('<II', 0x184D2A50, 0), [0,0,0,1,8], False),
    ('truncated-block', frame_B[:-1], metadata(frame_B), False),
    ('invalid-magic', bytes(4)+frame_B[4:], None, False),
]:
    case('frame-'+name, lambda d, f=frame, m=meta, b=bad_hash: failed_frame(d, f, m, b))


def cow_geometry(path):
    h = path.read_bytes()[:192]
    return dict(header=192, slots=struct.unpack_from('<Q', h, 48)[0],
                map_bytes=struct.unpack_from('<Q', h, 56)[0],
                data_offset=struct.unpack_from('<Q', h, 64)[0],
                count=struct.unpack_from('<Q', h, 32)[0])


def snapshot(geometry, generation, mapping, used=None, padding=False):
    snap = bytearray(geometry['map_bytes'])
    if used is None:
        used = sum(bool(x) for x in mapping)
    struct.pack_into('<8sQQQ', snap, 0, b'SKRMAP01', generation, used, geometry['count'])
    for i, slot in enumerate(mapping):
        struct.pack_into('<I', snap, 64+i*4, slot)
    if padding:
        snap[-1] = 1
    snap[32:64] = sha(snap)
    return snap


def seed_cow(d, chunks=CHUNKS):
    base = save(d, 'base.szb', container(chunks))
    cow = d/'overlay.cow'
    with Disk(base, cow, MIB) as disk:
        assert disk.write(5, b'PATCH') == 5
        assert FLUSH(disk.ptr)
        assert disk.info().generation == 2
    return base, cow, cow_geometry(cow)


def binding(d):
    base, cow, geometry = seed_cow(d)
    original = cow.read_bytes()
    changed = [bytes([A[0]^1])+A[1:], *CHUNKS[1:]]
    other = save(d, 'same-declared-sha-different-base.szb',
                 container(changed, claimed=sha(ORACLE)))
    assert other.read_bytes()[64:96] == base.read_bytes()[64:96]
    assert other.read_bytes()[128:160] != base.read_bytes()[128:160]
    Disk(other, cow, MIB, expect=False)
    assert cow.read_bytes() == original
    with Disk(base, cow, MIB) as disk:
        assert disk.read(5, 5) == (5, b'PATCH')
    return dict(original_digest_equal=True, verified_header_differs=True)


case('cow-specific-base-header-binding', binding)


def map_case(d, which):
    base, cow, geometry = seed_cow(d)
    blob = bytearray(cow.read_bytes())
    size = geometry['map_bytes']
    good = bytes(blob[192+size:192+2*size])
    count = geometry['count']
    mapping = [1] + [0]*(count-1)
    accepted = False
    if which == 'equal-identical':
        first = second = good
        accepted = True
    elif which == 'equal-conflicting-map':
        first, second = snapshot(geometry, 2, [0, 1]+[0]*(count-2)), good
    elif which == 'equal-conflicting-used':
        first, second = snapshot(geometry, 2, [0]*count), good
    elif which == 'fallback-bad-newest':
        bad = bytearray(good); bad[32] ^= 1
        first, second = bytes(blob[192:192+size]), bad
        accepted = True
    else:
        if which == 'duplicate-slots':
            mapping[1] = 1
            first = snapshot(geometry, 2, mapping, used=1)
        elif which == 'slot-above-used':
            mapping[0] = 2
            first = snapshot(geometry, 2, mapping, used=1)
        elif which == 'sparse-slot-coverage':
            first = snapshot(geometry, 2, mapping, used=2)
        elif which == 'used-over-cap':
            first = snapshot(geometry, 2, mapping, used=geometry['slots']+1)
        elif which == 'nonzero-padding':
            first = snapshot(geometry, 2, mapping, padding=True)
        elif which == 'zero-generation':
            first = snapshot(geometry, 0, mapping)
        elif which == 'bad-checksum':
            first = bytearray(good); first[32] ^= 1
        elif which == 'wrong-count':
            first = bytearray(good)
            struct.pack_into('<Q', first, 24, count+1)
            first[32:64] = bytes(32); first[32:64] = sha(first)
        else:
            raise AssertionError(which)
        second = first
    blob[192:192+size] = first
    blob[192+size:192+2*size] = second
    cow.write_bytes(blob)
    before = sha(blob)
    if accepted:
        with Disk(base, cow, MIB) as disk:
            if which == 'fallback-bad-newest':
                assert disk.info().generation == 1 and disk.info().dirty_chunks == 0
                assert disk.read(5, 5) == (5, A[5:10])
            else:
                assert disk.info().generation == 2
                assert disk.read(5, 5) == (5, b'PATCH')
    else:
        Disk(base, cow, MIB, expect=False)
    assert sha(cow.read_bytes()) == before


for name in ['equal-identical','equal-conflicting-map','equal-conflicting-used',
             'fallback-bad-newest','duplicate-slots','slot-above-used',
             'sparse-slot-coverage','used-over-cap','nonzero-padding',
             'zero-generation','bad-checksum','wrong-count']:
    case('cow-map-'+name, lambda d, n=name: map_case(d, n))


def cap_admission(d):
    chunks = [A]*20
    base = save(d, 'base.szb', container(chunks))
    cow = d/'overlay.cow'
    with Disk(base, cow, MIB) as disk:
        info = disk.info()
        assert 0 < info.slot_count < len(chunks)
        assert info.overlay_bytes <= MIB and cow.stat().st_size == info.overlay_bytes
        for i in range(info.slot_count):
            assert disk.write(i*CHUNK, b'Q') == 1
        assert FLUSH(disk.ptr)
        before = cow.read_bytes()
        # A callback spans an existing dirty chunk and an unallocated chunk.
        start = info.slot_count*CHUNK-1
        old = disk.read(start, 2)
        assert disk.write(start, b'XY') == 0
        assert disk.read(start, 2) == old
        assert cow.read_bytes() == before
        assert disk.write(len(chunks)*CHUNK-1, b'XX') == 0
        assert cow.read_bytes() == before
        assert disk.write(0, b'R') == 1
        assert FLUSH(disk.ptr)
        assert disk.info().dirty_chunks == info.slot_count
        assert disk.info().generation == 2
    return dict(total_file_cap=MIB, actual_bytes=len(before), usable_slots=info.slot_count,
                rejected_cross_chunk_callback_changes=0)


case('cow-cap-preflight-no-visible-or-file-changes', cap_admission)


def alignment_gap(d):
    base,cow,geometry=seed_cow(d)
    blob=bytearray(cow.read_bytes())
    gap=192+2*geometry['map_bytes']
    assert gap<geometry['data_offset']
    assert blob[gap:geometry['data_offset']]==bytes(geometry['data_offset']-gap)
    blob[gap]=0xa5
    cow.write_bytes(blob)
    Disk(base,cow,MIB,expect=False)
    assert cow.read_bytes()==blob
    return dict(nonzero_offset=gap,padding_end=geometry['data_offset'],
                malformed_metadata_refused=True)


case('cow-alignment-gap-nonzero-refused',alignment_gap)


def generation_wrap(d):
    base,cow,geometry=seed_cow(d)
    blob=bytearray(cow.read_bytes())
    snap=snapshot(geometry,MAX64,[1]+[0]*(geometry['count']-1))
    for copy in range(2):
        at=192+copy*geometry['map_bytes'];blob[at:at+len(snap)]=snap
    cow.write_bytes(blob)
    before_metadata=bytes(blob[:geometry['data_offset']])
    with Disk(base,cow,MIB) as disk:
        assert disk.info().generation==MAX64
        assert disk.write(2*CHUNK,b'new')==3
        C.set_errno(0)
        assert not FLUSH(disk.ptr) and C.get_errno()==errno.EOVERFLOW
        assert disk.info().generation==MAX64
        assert cow.read_bytes()[:geometry['data_offset']]==before_metadata
    with Disk(base,cow,MIB) as disk:
        assert disk.info().generation==MAX64 and disk.info().dirty_chunks==1
        assert disk.read(2*CHUNK,3)==(3,B[:3])
    return dict(wrap_refused=True,old_committed_mapping_preserved=True,
                unflushed_new_mapping_not_claimed_durable=True)


case('cow-generation-wrap-refuses-map-publication',generation_wrap)


def maximum_shape(d):
    count=8*1024**3//CHUNK
    zero=bytes(CHUNK)
    original=hashlib.sha256()
    for _ in range(count):
        original.update(zero)
    index=struct.pack('<QII32s',0,0,CHUNK,sha(zero))*count
    header=bytearray(HEADER)
    struct.pack_into('<8sIIIIQQQQQ32s32s',header,0,b'SKRZBLK1',1,HEADER,CHUNK,
                     0,8*1024**3,count,len(index),HEADER+len(index),HEADER+len(index),
                     original.digest(),sha(index))
    header[128:]=sha(header[:128])
    base=save(d,'maximum-zero-base.szb',header+index)
    too_small=d/'metadata-exceeds-cap.cow'
    Disk(base,too_small,MIB,expect=False)
    assert not too_small.exists()
    with Disk(base,d/'overlay.cow',2*MIB) as disk:
        info=disk.info()
        assert info.logical_bytes==8*1024**3
        assert info.memory_bytes<=8*MIB
        assert info.overlay_bytes<=2*MIB
        assert disk.read(info.logical_bytes-512,512)==(512,bytes(512))
        assert disk.write(info.logical_bytes-3,b'end')==3
        assert FLUSH(disk.ptr)
    with Disk(base,d/'overlay.cow',2*MIB) as disk:
        assert disk.read(8*1024**3-4,4)==(4,b'\0end')
    return dict(logical_bytes=8*1024**3,container_bytes=len(header)+len(index),
                memory_bytes=info.memory_bytes,overlay_bytes=info.overlay_bytes,
                cap_includes_metadata=True,full_zero_original_digest=original.hexdigest())


case('maximum-8gib-geometry-bounded-memory-and-cow-metadata-cap',maximum_shape)


def base_fd(disk, base):
    identity = base.stat()
    matches = []
    for entry in Path('/proc/self/fd').iterdir():
        try:
            item = entry.stat()
            if (item.st_dev,item.st_ino) == (identity.st_dev,identity.st_ino):
                matches.append(int(entry.name))
        except FileNotFoundError:
            pass
    assert len(matches) == 1
    assert fcntl.fcntl(matches[0], fcntl.F_GETFL) & os.O_ACCMODE == os.O_RDONLY
    return matches[0]


def injected_io(d, which):
    base = save(d, 'base.szb', VALID)
    cow = d/'overlay.cow'
    with Disk(base, cow, MIB) as disk:
        fd = disk.fd.value
        geometry = cow_geometry(cow)
        data_start = geometry['data_offset']
        if which == 'new-slot-prefix-unpublished':
            INJECT(2,fd,data_start,MAX64,17,0)
            assert disk.write(13,b'new') == 0 and HITS() >= 2
            CLEAR()
            assert disk.info().dirty_chunks == 0
            assert disk.read(0,CHUNK) == (CHUNK,A)
            assert disk.write(13,b'new') == 3
            assert disk.info().dirty_chunks == 1
        elif which == 'later-new-slot-committed-prefix':
            INJECT(2,fd,data_start,MAX64,CHUNK+17,0)
            assert disk.write(CHUNK-3,b'123456789') == 3 and HITS() >= 3
            CLEAR()
            assert disk.info().dirty_chunks == 1
            assert disk.read(CHUNK-3,9) == (9,b'123'+bytes(6))
        elif which == 'existing-slot-prefix':
            assert disk.write(0,b'Q') == 1
            INJECT(2,fd,data_start,MAX64,7,0)
            assert disk.write(13,b'0123456789abcdef') == 7 and HITS() >= 2
            CLEAR()
            assert disk.read(13,16) == (16,b'0123456'+A[20:29])
        elif which == 'cow-read-prefix':
            assert disk.write(0,b'Q') == 1
            INJECT(1,fd,data_start,MAX64,7,0)
            assert disk.read(13,16) == (7,A[13:20]+b'\xa5'*9)
            assert HITS() >= 2
            CLEAR()
        elif which == 'base-read-prefix-hidden':
            bfd = base_fd(disk,base)
            payload = struct.unpack_from('<Q',VALID,48)[0]
            INJECT(1,bfd,payload,MAX64,7,0)
            assert disk.read(0,CHUNK) == (0,b'\xa5'*CHUNK)
            assert HITS() >= 2
            CLEAR()
            assert disk.read(0,CHUNK) == (CHUNK,A)
        elif which == 'eintr-and-short-prefix-retries':
            INJECT(2,fd,data_start,MAX64,CHUNK,2)
            assert disk.write(13,b'new') == 3 and HITS() == 3
            CLEAR()
            INJECT(3,fd,0,MAX64,2,2)
            assert FLUSH(disk.ptr) and HITS() == 4
            CLEAR()
        elif which in ['data-sync-error','map-write-prefix-error','map-sync-error']:
            assert disk.write(0,b'Q') == 1
            if which == 'data-sync-error':
                INJECT(3,fd,0,MAX64,0,0)
            elif which == 'map-write-prefix-error':
                at = 192+geometry['map_bytes']
                INJECT(2,fd,at,at+geometry['map_bytes'],17,0)
            else:
                INJECT(3,fd,0,MAX64,1,0)
            assert not FLUSH(disk.ptr)
            assert HITS() and disk.info().generation == 1
            assert disk.info().dirty_chunks == 1
            assert disk.read(0,1) == (1,b'Q')
            CLEAR()
            assert FLUSH(disk.ptr) and disk.info().generation == 2
        else:
            raise AssertionError(which)
        assert FLUSH(disk.ptr)
        expected = disk.read(0,len(ORACLE))
    with Disk(base,cow,MIB) as reopened:
        assert reopened.read(0,len(ORACLE)) == expected
    assert base.read_bytes() == VALID


for name in ['new-slot-prefix-unpublished','later-new-slot-committed-prefix',
             'existing-slot-prefix','cow-read-prefix','base-read-prefix-hidden',
             'eintr-and-short-prefix-retries','data-sync-error',
             'map-write-prefix-error','map-sync-error']:
    case('io-'+name,lambda d,n=name: injected_io(d,n))


def filesystem(d):
    base = save(d,'base.szb',VALID)
    symlink = d/'symlink'; symlink.symlink_to(base)
    fifo = d/'fifo'; os.mkfifo(fifo)
    for path in [d, symlink, fifo, '/dev/null', '/proc/self/status']:
        Disk(path,expect=False)
    absent = d/'absent'
    Disk(absent,expect=False)
    assert not absent.exists()
    cow = d/'overlay.cow'
    with Disk(base,cow,MIB) as disk:
        assert base_fd(disk,base) >= 0
        for path, mode in [(base,fcntl.LOCK_EX),(cow,fcntl.LOCK_SH),(cow,fcntl.LOCK_EX)]:
            fd = os.open(path,os.O_RDONLY)
            try:
                try:
                    fcntl.flock(fd,mode|fcntl.LOCK_NB)
                except BlockingIOError:
                    pass
                else:
                    raise AssertionError('required advisory lock missing')
            finally:
                os.close(fd)
    original = base.read_bytes()
    alias = d/'base-hardlink'; os.link(base,alias)
    for path in [base,alias,symlink,fifo,d,'/dev/null','/proc/self/status']:
        Disk(base,path,MIB,expect=False)
    assert base.read_bytes() == original
    # Rename the parent directory (not the pinned file inode), replace its name.
    folder = d/'pinned'; folder.mkdir()
    target = save(folder,'base.szb',VALID)
    with Disk(target) as disk:
        folder.rename(d/'moved')
        folder.mkdir()
        save(folder,'base.szb',container([B,*CHUNKS[1:]]))
        assert disk.read(0,CHUNK) == (CHUNK,A)
    return dict(final_symlink_fifo_device_proc_directory_rejected=True,
                base_hardlink_cow_rejected=True,pinned_inode_read_preserved=True)


case('filesystem-opener-locks-aliases-pinned-path',filesystem)


def external_change(d,which):
    base,cow,geometry=seed_cow(d)
    with Disk(base,cow,MIB) as disk:
        assert disk.read(CHUNK,CHUNK) == (CHUNK,bytes(CHUNK))
        target=base if which.startswith('base') else cow
        with target.open('r+b') as file:
            if which.endswith('truncate'):
                file.truncate(target.stat().st_size-1)
            elif which.endswith('extend'):
                file.truncate(target.stat().st_size+1)
            else:
                file.seek(-1,2); current=file.read(1); file.seek(-1,2)
                file.write(bytes([current[0]^1]));file.flush();os.fsync(file.fileno())
        after=target.read_bytes()
        assert disk.read(0,3) == (0,b'\xa5'*3)
        assert disk.read(CHUNK,3) == (0,b'\xa5'*3)  # cached-base access also refuses
        assert disk.write(0,b'bad') == 0 and not FLUSH(disk.ptr)
        assert target.read_bytes() == after


for name in ['base-truncate','base-extend','base-same-size-edit','cow-truncate','cow-extend']:
    case('external-'+name,lambda d,n=name: external_change(d,n))


def cap_arguments(d):
    base=save(d,'base.szb',VALID)
    for i,limit in enumerate([0,1,MIB-1,MIB+1,1024*MIB+MIB,MAX64]):
        cow=d/f'invalid-{i}.cow'
        Disk(base,cow,limit,expect=False)
        assert not cow.exists()
    Disk(base,None,MIB,expect=False)
    invalid=d/'empty-existing';invalid.write_bytes(b'')
    Disk(base,invalid,MIB,expect=False)
    assert invalid.read_bytes()==b''
    return dict(invalid_caps_create_files=False,existing_empty_not_initialized=True)


case('cow-invalid-cap-and-existing-empty-no-side-effects',cap_arguments)

report=dict(schema='skrillex-independent-compressed-block-review-v1',
            frozen_source=SOURCE_MANIFEST,
            test_sha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
            wrappers_sha256=hashlib.sha256(ARGS.io_faults.read_bytes()).hexdigest(),
            binary_sha256=hashlib.sha256(LIBRARY.read_bytes()).hexdigest(),
            zstd_version=Z.ZSTD_versionString().decode(),
            cases=CASES,passed=sum(c['status']=='PASS' for c in CASES),
            failed=sum(c['status']=='FAIL' for c in CASES),
            production_files_modified=False,physical_execution=False,
            source_verified_unchanged=SOURCE_MANIFEST == {name: hashlib.sha256(
                (ARGS.source_root/name).read_bytes()).hexdigest() for name in SOURCE_FILES},
            scope='frozen standalone host backend; integration and ARM controls by author')
(ROOT/'result.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({k:report[k] for k in ['passed','failed','binary_sha256','zstd_version']}))
sys.exit(bool(report['failed']) or not report['source_verified_unchanged'])
