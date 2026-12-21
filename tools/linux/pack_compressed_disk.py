#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a new, indexed immutable disk; never modify the original image."""
import argparse
import ctypes
import ctypes.util
import errno
import fcntl
import hashlib
import json
import os
import pathlib
import stat
import struct
import tempfile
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
    record_path = pathlib.Path(str(output) + ".json")
    # Refuse a known receipt collision before creating an archive (which
    # may be several GiB). lstat also detects dangling symlinks. The final
    # hard link still refuses a collision that appears after this check.
    try:
        record_path.lstat()
    except FileNotFoundError:
        pass
    else:
        raise FileExistsError(errno.EEXIST, "receipt already exists", str(record_path))
    parent_info = record_path.parent.stat()
    parent_identity = (parent_info.st_dev, parent_info.st_ino)
    def verify_output_parent():
        named = record_path.parent.stat()
        if (named.st_dev, named.st_ino) != parent_identity:
            raise ValueError("packed output directory changed before publication")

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
            payload_digest = hashlib.sha256()
            omitted = 0
            try:
                # O_EXCL refuses existing output files, including symlinks.
                verify_output_parent()
                archive_parent_fd = os.open(output.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
                try:
                    archive_parent = os.fstat(archive_parent_fd)
                    if (archive_parent.st_dev, archive_parent.st_ino) != parent_identity:
                        raise ValueError("packed output directory changed before archive creation")
                    out_fd = os.open(output.name, os.O_RDWR | os.O_CREAT | os.O_EXCL |
                                     os.O_NOFOLLOW | os.O_CLOEXEC, 0o600, dir_fd=archive_parent_fd)
                finally:
                    os.close(archive_parent_fd)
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
                            payload_digest.update(encoded)
                        struct.pack_into("<QII32s", index, number * ENTRY,
                                         offset, size, len(raw), raw_hash)
                    original_hash = digest.hexdigest()
                    if original.read(1) or identity(os.fstat(fd)) != identity(before):
                        raise ValueError("original changed during packing")
                    # The descriptor may still name the original inode after
                    # its parent directory has been replaced. Do not publish a
                    # receipt identifying a pathname that now refers elsewhere.
                    try:
                        named = source.stat(follow_symlinks=False)
                    except OSError as exc:
                        raise ValueError("original source path changed during packing") from exc
                    if not stat.S_ISREG(named.st_mode) or identity(named) != identity(before):
                        raise ValueError("original source path changed during packing")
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
                    sealed_output = os.fstat(out.fileno())
                    os.fsync(out.fileno())
                    output_info = os.fstat(out.fileno())
                    archive_hash = hashlib.sha256()
                    out.seek(0)
                    # A digest of the readback alone could certify corrupt
                    # bytes written during fsync, including same-tick changes.
                    read_header = out.read(HEADER)
                    read_index = out.read(len(index))
                    if read_header != header or read_index != index:
                        raise ValueError("packed output changed during file sync")
                    archive_hash.update(read_header)
                    archive_hash.update(read_index)
                    read_payload = hashlib.sha256()
                    # Bound the readback by the extent originally written;
                    # a concurrently growing file must not prolong hashing.
                    remaining = length - payload
                    while remaining:
                        data = out.read(min(1024 * 1024, remaining))
                        if not data:
                            raise ValueError("packed output changed during file sync")
                        remaining -= len(data)
                        archive_hash.update(data)
                        read_payload.update(data)
                    if out.read(1) or read_payload.digest() != payload_digest.digest():
                        raise ValueError("packed output changed during file sync")
                    if identity(os.fstat(out.fileno())) != identity(output_info):
                        raise ValueError("packed output changed during hashing")
                    try:
                        named_output = output.stat(follow_symlinks=False)
                    except OSError as exc:
                        raise ValueError("packed output path changed during packing") from exc
                    if (not stat.S_ISREG(named_output.st_mode)
                            or identity(named_output) != identity(output_info)
                            or output_info.st_size != length):
                        raise ValueError("packed output path changed during packing")
                    if (output_info.st_mode != sealed_output.st_mode
                            or identity(output_info) != identity(sealed_output)):
                        raise ValueError("packed output changed during file sync")
                    # Output sealing/hashing may take a substantial time.
                    # Revalidate both the pinned original and its pathname
                    # before releasing the source descriptor.
                    if identity(os.fstat(fd)) != identity(before):
                        raise ValueError("original changed while sealing packed output")
                    try:
                        named = source.stat(follow_symlinks=False)
                    except OSError as exc:
                        raise ValueError("original source path changed during sealing") from exc
                    if not stat.S_ISREG(named.st_mode) or identity(named) != identity(before):
                        raise ValueError("original source path changed during sealing")
            finally:
                lib.ZSTD_freeCCtx(context)
        # Keep the shared source lock until the receipt has been published.
        receipt = dict(schema="skrillex-compressed-block-v1", original=str(source),
                       original_bytes=before.st_size, original_allocated_bytes=before.st_blocks * 512,
                       original_sha256=original_hash, original_open="O_RDONLY",
                       original_identity=list(identity(before)), output=str(output),
                       bytes=output_info.st_size, sha256=archive_hash.hexdigest(),
                       chunk_bytes=CHUNK, chunk_count=count, zero_chunks=omitted,
                       index_bytes=len(index), level=level,
                       zstd_version=lib.ZSTD_versionString().decode(),
                       all_nonzero_chunks_roundtrip_equal=True,
                       elapsed_seconds=time.monotonic() - started,
                       guest_modified=False, physical_execution=False)
        # Write a complete receipt before exposing its final name. A hard link
        # publishes atomically without replacing an existing file or symlink.
        expected_record = (json.dumps(receipt, indent=2) + "\n").encode("ascii")
        verify_output_parent()
        receipt_parent_fd = os.open(record_path.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
        try:
            opened_parent = os.fstat(receipt_parent_fd)
            if (opened_parent.st_dev, opened_parent.st_ino) != parent_identity:
                raise ValueError("packed output directory changed before receipt creation")
            # Keep creation, publication and cleanup anchored to the original
            # directory even if its pathname is concurrently replaced.
            pinned_parent = pathlib.Path(f"/proc/self/fd/{receipt_parent_fd}")
            record_fd, temporary = tempfile.mkstemp(prefix=".pack-receipt-", dir=pinned_parent)
            try:
                with os.fdopen(record_fd, "w", closefd=False) as record:
                    json.dump(receipt, record, indent=2)
                    record.write("\n")
                    record.flush()
                    sealed_record = os.fstat(record.fileno())
                    os.fsync(record.fileno())
                    # Serialization and fsync can take time; do not publish a receipt
                    # for a source or packed file that changed during that interval.
                    for path, snapshot, label in ((source, before, "original source"),
                                                  (output, output_info, "packed output")):
                        try:
                            named = path.stat(follow_symlinks=False)
                        except OSError as exc:
                            raise ValueError(f"{label} changed before receipt publication") from exc
                        if named.st_mode != snapshot.st_mode or identity(named) != identity(snapshot):
                            raise ValueError(f"{label} changed before receipt publication")
                    current_source = os.fstat(fd)
                    if current_source.st_mode != before.st_mode or identity(current_source) != identity(before):
                        raise ValueError("original changed before receipt publication")
                    # Source checks can block on I/O. Re-read the sealed receipt
                    # afterwards, keeping its original descriptor open until link.
                    if os.pread(record.fileno(), len(expected_record) + 1, 0) != expected_record:
                        raise ValueError("temporary receipt changed before publication")
                    current_record = os.fstat(record.fileno())
                    if (current_record.st_mode != sealed_record.st_mode
                            or identity(current_record) != identity(sealed_record)):
                        raise ValueError("temporary receipt changed before publication")
                    named_record = os.lstat(temporary)
                    if (not stat.S_ISREG(named_record.st_mode)
                            or named_record.st_mode != sealed_record.st_mode
                            or identity(named_record) != identity(sealed_record)):
                        raise ValueError("temporary receipt changed before publication")
                    verify_output_parent()
                    os.link(temporary, pinned_parent / record_path.name)
            finally:
                # The name can be replaced even inside the pinned directory.
                # Keep the original inode pinned until cleanup and never
                # knowingly unlink an unrelated replacement.
                try:
                    owned = os.fstat(record_fd)
                    try:
                        named = os.lstat(temporary)
                    except FileNotFoundError:
                        pass
                    else:
                        if (named.st_dev, named.st_ino) == (owned.st_dev, owned.st_ino):
                            os.unlink(temporary)
                        else:
                            raise ValueError("temporary receipt changed before cleanup")
                finally:
                    os.close(record_fd)
        finally:
            os.close(receipt_parent_fd)
        # File fsync alone does not persist directory entries. Both the
        # archive and its receipt share this parent; sync their names before
        # reporting success, while the original is still locked.
        published = record_path.lstat()
        # link/unlink legitimately change ctime, but must preserve the inode,
        # mode, size and mtime of the sealed receipt.
        if (not stat.S_ISREG(published.st_mode)
                or published.st_mode != sealed_record.st_mode
                or identity(published)[:-1] != identity(sealed_record)[:-1]):
            raise ValueError("published receipt changed")
        # Publication necessarily changes ctime, so metadata alone cannot
        # distinguish an in-place rewrite during link/unlink. Read back the
        # exact bounded receipt through a non-redirecting descriptor.
        def verify_receipt_bytes():
            receipt_fd = os.open(record_path, os.O_RDONLY | os.O_NOFOLLOW |
                                 os.O_NONBLOCK | os.O_CLOEXEC)
            with os.fdopen(receipt_fd, "rb") as stream:
                opened = os.fstat(stream.fileno())
                if (opened.st_mode != published.st_mode
                        or identity(opened) != identity(published)
                        or stream.read(len(expected_record) + 1) != expected_record
                        or identity(os.fstat(stream.fileno())) != identity(published)):
                    raise ValueError("published receipt changed")
        verify_receipt_bytes()
        directory_fd = os.open(record_path.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
        try:
            directory_info = os.fstat(directory_fd)
            if (directory_info.st_dev, directory_info.st_ino) != parent_identity:
                raise ValueError("packed output directory changed before sync")
            os.fsync(directory_fd)
            named_directory = record_path.parent.stat()
            if (named_directory.st_dev, named_directory.st_ino) != parent_identity:
                raise ValueError("packed output directory changed during sync")
            # Verify receipt contents before the final pathname/source checks:
            # this read can itself take time or race a pathname replacement.
            verify_receipt_bytes()
            # Do not report success for files changed while the final
            # durability barrier or receipt verification was in flight.
            for path, snapshot, label in ((source, before, "original source"),
                                          (output, output_info, "packed output"),
                                          (record_path, published, "published receipt")):
                try:
                    named = path.lstat()
                except OSError as exc:
                    raise ValueError(f"{label} changed during directory sync") from exc
                if named.st_mode != snapshot.st_mode or identity(named) != identity(snapshot):
                    raise ValueError(f"{label} changed during directory sync")
            if identity(os.fstat(fd)) != identity(before):
                raise ValueError("original changed during directory sync")
            verify_output_parent()
        finally:
            os.close(directory_fd)
        return receipt
    finally:
        os.close(fd)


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
