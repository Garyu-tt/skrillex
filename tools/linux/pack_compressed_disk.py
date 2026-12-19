#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a new, indexed immutable disk; never modify the original image."""
import argparse
import ctypes
import ctypes.util
import fcntl
import hashlib
import json
import os
import pathlib
import stat
import struct
import time

CHUNK = 65536
HEADER = 160
ENTRY = 48
MAX_IMAGE = 8 * 1024**3
MAGIC = b"SKRZBLK1"


def identity(info):
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def library():
    lib = ctypes.CDLL(ctypes.util.find_library("zstd") or "libzstd.so.1")
    lib.ZSTD_createCCtx.restype = ctypes.c_void_p
    lib.ZSTD_freeCCtx.argtypes = [ctypes.c_void_p]
    lib.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
    lib.ZSTD_compressBound.restype = ctypes.c_size_t
    lib.ZSTD_compressCCtx.argtypes = [ctypes.c_void_p, ctypes.c_void_p,
                                    ctypes.c_size_t, ctypes.c_void_p,
                                    ctypes.c_size_t, ctypes.c_int]
    lib.ZSTD_compressCCtx.restype = ctypes.c_size_t
    lib.ZSTD_decompress.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                   ctypes.c_void_p, ctypes.c_size_t]
    lib.ZSTD_decompress.restype = ctypes.c_size_t
    lib.ZSTD_isError.argtypes = [ctypes.c_size_t]
    lib.ZSTD_isError.restype = ctypes.c_uint
    lib.ZSTD_versionString.restype = ctypes.c_char_p
    return lib


def pack(source, output, *, level=6, expected=None):
    if type(level) is not int or not 1 <= level <= 19:
        raise ValueError("compression level must be an integer from 1 to 19")
    if expected is not None and (not isinstance(expected, str) or len(expected) != 64 or
                                 any(c not in "0123456789abcdefABCDEF" for c in expected)):
        raise ValueError("expected SHA256 must contain exactly 64 hexadecimal digits")
    started = time.monotonic()
    source, output = pathlib.Path(source), pathlib.Path(output)
    receipt_path = pathlib.Path(str(output) + ".json")
    # Refuse even a dangling symlink or FIFO before creating the archive.
    # Exclusive receipt creation below remains necessary for concurrent writers.
    try:
        receipt_path.lstat()
    except FileNotFoundError:
        pass
    else:
        raise FileExistsError(f"receipt already exists: {receipt_path}")
    pin = os.open(source, os.O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        before = os.fstat(pin)
        if not stat.S_ISREG(before.st_mode) or not 0 < before.st_size <= MAX_IMAGE or before.st_size % 512:
            raise ValueError("original must be a nonempty regular disk of whole sectors, at most 8 GiB")
        fd = os.open(f"/proc/self/fd/{pin}", os.O_RDONLY | os.O_CLOEXEC)
    finally:
        os.close(pin)
    try:
        fcntl.flock(fd, fcntl.LOCK_SH | fcntl.LOCK_NB)
        if identity(os.fstat(fd)) != identity(before):
            raise ValueError("original identity changed while opening")
        with os.fdopen(fd, "rb", closefd=False) as original:
            count = (before.st_size + CHUNK - 1) // CHUNK
            index = bytearray(count * ENTRY)
            payload = HEADER + len(index)
            lib = library()
            context = lib.ZSTD_createCCtx()
            if not context:
                raise MemoryError("Zstd compression context")
            compressed = ctypes.create_string_buffer(lib.ZSTD_compressBound(CHUNK))
            decoded = ctypes.create_string_buffer(CHUNK)
            zeros = bytes(CHUNK)
            digest = hashlib.sha256()
            payload_hash = hashlib.sha256()
            omitted = 0
            try:
                # O_EXCL refuses existing output files, including symlinks.
                out_fd = os.open(output, os.O_RDWR | os.O_CREAT | os.O_EXCL |
                                 os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
                with os.fdopen(out_fd, "w+b") as out:
                    out.write(bytes(HEADER))
                    out.write(index)
                    for number in range(count):
                        raw = original.read(min(CHUNK, before.st_size - number * CHUNK))
                        wanted = min(CHUNK, before.st_size - number * CHUNK)
                        if len(raw) != wanted:
                            raise ValueError("original truncated during packing")
                        digest.update(raw)
                        raw_hash = hashlib.sha256(raw).digest()
                        if raw == zeros[:len(raw)]:
                            offset, size = 0, 0
                            omitted += 1
                        else:
                            size = lib.ZSTD_compressCCtx(context, compressed, len(compressed),
                                                       raw, len(raw), level)
                            if lib.ZSTD_isError(size) or size > CHUNK + 1024:
                                raise ValueError("bounded Zstd compression failed")
                            restored = lib.ZSTD_decompress(decoded, len(raw), compressed, size)
                            if lib.ZSTD_isError(restored) or restored != len(raw) or decoded.raw[:restored] != raw:
                                raise ValueError("Zstd round trip differs from original bytes")
                            offset = out.tell()
                            encoded = compressed.raw[:size]
                            out.write(encoded)
                            payload_hash.update(encoded)
                        struct.pack_into("<QII32s", index, number * ENTRY,
                                         offset, size, len(raw), raw_hash)
                    original_hash = digest.hexdigest()
                    if original.read(1) or identity(os.fstat(fd)) != identity(before):
                        raise ValueError("original changed during packing")
                    if expected and original_hash.lower() != expected.lower():
                        raise ValueError("original SHA256 does not match the pinned image")
                    length = out.tell()
                    header = bytearray(HEADER)
                    struct.pack_into("<8sIIIIQQQQQ32s32s", header, 0,
                                     MAGIC, 1, HEADER, CHUNK, 0, before.st_size,
                                     count, len(index), payload, length,
                                     digest.digest(), hashlib.sha256(index).digest())
                    header[128:] = hashlib.sha256(header[:128]).digest()
                    out.seek(HEADER)
                    out.write(index)
                    out.seek(0)
                    out.write(header)
                    out.flush()
                    written_identity = os.fstat(out.fileno())
                    os.fsync(out.fileno())
                    # Certify the archive we wrote, not a replacement opened
                    # by pathname after the writer descriptor has been closed.
                    packed_identity = os.fstat(out.fileno())
                    if (packed_identity.st_size != length or
                            identity(packed_identity) != identity(written_identity)):
                        raise ValueError("output identity or size changed during packing")
                    out.seek(0)
                    if out.read(HEADER) != header or out.read(len(index)) != index:
                        raise ValueError("output identity or metadata changed before receipt")
                    archive_hash = hashlib.sha256(header)
                    archive_hash.update(index)
                    verified_payload = hashlib.sha256()
                    for data in iter(lambda: out.read(1024 * 1024), b""):
                        archive_hash.update(data)
                        verified_payload.update(data)
                    if (verified_payload.digest() != payload_hash.digest() or
                            identity(os.fstat(out.fileno())) != identity(packed_identity) or
                            identity(output.lstat()) != identity(packed_identity)):
                        raise ValueError("output identity changed before receipt")
                    # Metadata can retain its timestamp on a coarse filesystem.
                    # Re-read the original through the pinned descriptor, bounded
                    # to the original size, before certifying the source hash.
                    original.seek(0)
                    confirmed = hashlib.sha256()
                    remaining = before.st_size
                    while remaining:
                        block = original.read(min(1024 * 1024, remaining))
                        if not block:
                            raise ValueError("original identity changed before receipt")
                        confirmed.update(block)
                        remaining -= len(block)
                    if (original.read(1) or confirmed.hexdigest() != original_hash or
                            identity(os.fstat(fd)) != identity(before) or
                            identity(source.lstat()) != identity(before)):
                        raise ValueError("original identity changed before receipt")
            finally:
                lib.ZSTD_freeCCtx(context)
    finally:
        os.close(fd)
    receipt = dict(schema="skrillex-compressed-block-v1", original=str(source),
                   original_bytes=before.st_size, original_allocated_bytes=before.st_blocks * 512,
                   original_sha256=original_hash, original_open="O_RDONLY",
                   original_identity=list(identity(before)), output=str(output),
                   bytes=packed_identity.st_size, sha256=archive_hash.hexdigest(),
                   chunk_bytes=CHUNK, chunk_count=count, zero_chunks=omitted,
                   index_bytes=len(index), level=level,
                   zstd_version=lib.ZSTD_versionString().decode(),
                   all_nonzero_chunks_roundtrip_equal=True,
                   elapsed_seconds=time.monotonic() - started,
                   guest_modified=False, physical_execution=False)
    if identity(output.lstat()) != identity(packed_identity):
        raise ValueError("output identity changed before receipt")
    if identity(source.lstat()) != identity(before):
        raise ValueError("original identity changed before receipt")
    with receipt_path.open("x") as record:
        json.dump(receipt, record, indent=2)
        record.write("\n")
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--level", type=int, default=6, choices=range(1, 20))
    parser.add_argument("--expect-sha256")
    args = parser.parse_args()
    if args.expect_sha256 is not None and (len(args.expect_sha256) != 64 or
                              any(c not in "0123456789abcdefABCDEF" for c in args.expect_sha256)):
        parser.error("--expect-sha256 requires exactly 64 hexadecimal digits")
    print(json.dumps(pack(args.original, args.output, level=args.level,
                          expected=args.expect_sha256), indent=2), flush=True)


if __name__ == "__main__":
    main()
