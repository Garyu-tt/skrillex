#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Expand gzip members of an initramfs without extracting/repacking guest files.

This opt-in host preparation tool accepts newc/crc archives with trailers, zero
padding and gzip members containing such archives. It preserves every archive
byte, including metadata, hard-link identities, order and TRAILER!!! records.
Only compression and, when needed, inter-archive zero padding change. Other
compression formats and trailerless archives are rejected, never guessed.
The output uses the ordinary Linux initrd boot buffer. It is not a guest patch.
"""

import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import stat
import struct
import zlib


MAX_BYTES = 512 * 1024 * 1024
DEFAULT_BYTES = 128 * 1024 * 1024
MAGIC = (b"070701", b"070702")
HEX = frozenset(b"0123456789abcdefABCDEF")


class FormatError(ValueError):
    """The input is outside the explicitly supported, validated subset."""


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def padding(data, start, end):
    if end > len(data) or any(data[start:end]):
        raise FormatError("truncated or nonzero CPIO alignment padding")


def archive(data, start):
    """Validate one complete archive; return its exact byte span and summary."""
    pos = start
    entries = 0
    while True:
        if pos % 4 or pos + 110 > len(data) or data[pos:pos + 6] not in MAGIC:
            raise FormatError("missing, unaligned or unsupported CPIO header/trailer")
        header = data[pos:pos + 110]
        if any(c not in HEX for c in header[6:]):
            raise FormatError("non-hex CPIO header")
        fields = [int(header[i:i + 8], 16) for i in range(6, 110, 8)]
        mode, size, namesize, checksum = fields[1], fields[6], fields[11], fields[12]
        if not 1 <= namesize <= 4096:
            raise FormatError("CPIO filename extent outside 1..4096")
        name_end = pos + 110 + namesize
        if name_end > len(data):
            raise FormatError("truncated CPIO filename")
        name = data[pos + 110:name_end]
        if name[-1] != 0:
            raise FormatError("CPIO filename is not NUL terminated")
        name, zeros = name.split(b"\0", 1)
        if not name or any(zeros):
            raise FormatError("empty CPIO filename or nonzero bytes after its terminator")
        begin = (name_end + 3) & ~3
        end = begin + size
        next_pos = (end + 3) & ~3
        if end > len(data):
            raise FormatError("truncated CPIO data")
        padding(data, name_end, begin)
        padding(data, end, next_pos)
        if header[:6] == b"070701" and checksum:
            raise FormatError("newc checksum field must be zero")
        if header[:6] == b"070702" and sum(memoryview(data)[begin:end]) & 0xFFFFFFFF != checksum:
            raise FormatError("CPIO crc-format byte sum mismatch")
        entries += 1
        if name == b"TRAILER!!!":
            if size:
                raise FormatError("CPIO trailer contains data")
            raw = memoryview(data)[start:next_pos]
            return next_pos, {"bytes": len(raw), "sha256": sha256(raw),
                              "entries_including_trailer": entries}
        if size and stat.S_IFMT(mode) not in (stat.S_IFREG, stat.S_IFLNK):
            raise FormatError("data attached to a non-file/non-symlink CPIO entry")
        pos = next_pos


NONZERO_BYTE = re.compile(rb"[^\x00]")


def zero_end(data, pos):
    # Search the buffer directly in C; avoid a Python iteration per padding byte.
    match = NONZERO_BYTE.search(data, pos)
    return len(data) if match is None else match.start()


def cpio_stream(data):
    """Validate decompressed bytes, retaining independent trailer boundaries."""
    pos = 0
    records = []
    while pos < len(data):
        pos = zero_end(data, pos)
        if pos == len(data):
            break
        pos, record = archive(data, pos)
        records.append(record)
    if not records:
        raise FormatError("empty CPIO stream")
    return records


def expand_bytes(data, max_output_bytes=DEFAULT_BYTES):
    if not 0 < max_output_bytes <= MAX_BYTES or not data:
        raise FormatError("empty input or invalid output limit")
    output = bytearray()
    records = []
    members = []
    inserted_padding = 0
    pos = 0

    def append(block):
        if len(block) > max_output_bytes - len(output):
            raise FormatError("expanded initramfs exceeds output limit")
        output.extend(block)

    def align_output():
        nonlocal inserted_padding
        extra = (-len(output)) % 4
        append(b"\0" * extra)
        inserted_padding += extra

    while pos < len(data):
        if data[pos] == 0:
            end = zero_end(data, pos)
            append(memoryview(data)[pos:end])
            pos = end
            continue
        if data[pos:pos + 6] in MAGIC:
            end, record = archive(data, pos)
            align_output()
            members.append({"kind": "cpio", "source_offset": pos,
                            "source_bytes": end - pos, "output_offset": len(output),
                            "output_bytes": end - pos})
            append(memoryview(data)[pos:end])
            records.append(record)
            pos = end
            continue
        if data[pos:pos + 2] != b"\x1f\x8b":
            raise FormatError("unsupported member magic or trailing nonzero data")
        align_output()
        decoder = zlib.decompressobj(31)
        # Feed bounded slices: passing the entire remaining suffix for every
        # member repeatedly copies compressed input and unused_data.
        decoded = bytearray()
        cursor = pos
        limit = max_output_bytes - len(output)
        try:
            tail = b""
            while not decoder.eof:
                if tail:
                    block = tail
                elif cursor < len(data):
                    end = min(cursor + 64 * 1024, len(data))
                    block = memoryview(data)[cursor:end]
                    cursor = end
                else:
                    block = b""
                # Bound each temporary decompressed allocation even for a highly
                # compressible member. Drain unconsumed input before advancing.
                chunk = decoder.decompress(block, min(64 * 1024, limit - len(decoded) + 1))
                decoded.extend(chunk)
                if len(decoded) > limit:
                    raise FormatError("expanded initramfs exceeds output limit")
                tail = decoder.unconsumed_tail
                if not decoder.eof and not chunk and (not block or len(tail) == len(block)):
                    raise FormatError("truncated gzip stream or output limit reached")
        except zlib.error as exc:
            raise FormatError("gzip header/stream/CRC/size validation failed: " + str(exc)) from exc
        if not decoder.eof:
            raise FormatError("truncated gzip stream or output limit reached")
        consumed = cursor - pos - len(decoder.unused_data)
        if consumed <= 0:
            raise FormatError("gzip decoder made no progress")
        decoded_records = cpio_stream(decoded)
        members.append({"kind": "gzip", "source_offset": pos,
                        "source_bytes": consumed, "source_sha256": sha256(data[pos:pos + consumed]),
                        "output_offset": len(output), "output_bytes": len(decoded),
                        "decoded_sha256": sha256(decoded), "archives": len(decoded_records)})
        append(decoded)
        records.extend(decoded_records)
        pos += consumed

    # Independent parse of the final boot buffer checks placement/alignment and
    # exact archive identities, not merely a count of filenames.
    if cpio_stream(output) != records:
        raise FormatError("output archive identity/order differs from the decoded input")
    digest = hashlib.sha256()
    for record in records:
        digest.update(struct.pack("<Q", record["bytes"]))
        digest.update(bytes.fromhex(record["sha256"]))
    report = {
        "schema": "p1-stock-initramfs-expansion-v1",
        "input_bytes": len(data), "input_sha256": sha256(data),
        "output_bytes": len(output), "output_sha256": sha256(output),
        "max_output_bytes": max_output_bytes, "zlib_runtime": zlib.ZLIB_RUNTIME_VERSION,
        "gzip_members": sum(x["kind"] == "gzip" for x in members),
        "inserted_inter_archive_zero_bytes": inserted_padding,
        "cpio_archives": records, "archive_sequence_sha256": digest.hexdigest(),
        "members": members, "all_cpio_archive_bytes_and_order_preserved": True,
        "guest_files_extracted_or_repacked": False,
        "physical_execution": False, "requires_new_memory_admission": True,
    }
    return bytes(output), report


def identity(s):
    return {k: getattr(s, k) for k in ("st_dev", "st_ino", "st_mode", "st_size",
                                      "st_mtime_ns", "st_ctime_ns")}


def read_bounded(fd, limit):
    chunks = []
    total = 0
    while True:
        chunk = os.read(fd, min(1024 * 1024, limit + 1 - total))
        if not chunk:
            return b"".join(chunks)
        total += len(chunk)
        if total > limit:
            raise FormatError("input exceeds explicit input limit")
        chunks.append(chunk)


def verify_source_identity(source, fd, expected):
    if identity(os.fstat(fd)) != expected:
        raise FormatError("input identity/content changed during preparation")
    try:
        named = source.stat(follow_symlinks=False)
    except OSError as exc:
        raise FormatError("input path identity changed during preparation") from exc
    if identity(named) != expected:
        raise FormatError("input path identity changed during preparation")


def verify_saved_output(path, expected_hash, expected_size, expected_identity=None):
    # Open nonblocking before fstat, just as for the source: a replaced
    # pathname must not turn verification into a blocking FIFO read.
    try:
        fd = os.open(path, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | os.O_NONBLOCK)
        with os.fdopen(fd, "rb", buffering=0) as stream:
            before = os.fstat(stream.fileno())
            actual = identity(before)
            if (not stat.S_ISREG(before.st_mode) or before.st_size != expected_size
                    or (expected_identity is not None and actual != expected_identity)):
                raise OSError("saved output differs from validated boot buffer")
            # A concurrent append must not turn a bounded boot buffer into an
            # unbounded read. Read at most the declared size plus one byte.
            digest = hashlib.sha256()
            remaining = expected_size
            while remaining:
                chunk = stream.read(min(1024 * 1024, remaining))
                if not chunk:
                    raise OSError("saved output differs from validated boot buffer")
                digest.update(chunk)
                remaining -= len(chunk)
            if (stream.read(1) or digest.hexdigest() != expected_hash
                    or identity(os.fstat(stream.fileno())) != actual
                    or identity(path.stat(follow_symlinks=False)) != actual):
                raise OSError("saved output differs from validated boot buffer")
    except OSError as exc:
        raise OSError("saved output differs from validated boot buffer") from exc
    return actual


def prepare(source, destination, expected_sha256, max_input_bytes, max_output_bytes):
    if not 0 < max_input_bytes <= MAX_BYTES:
        raise FormatError("input limit outside 1..512 MiB")
    source = Path(source).absolute()
    destination = Path(destination).absolute()
    # A FIFO/device must not block before fstat can refuse non-regular input.
    fd = os.open(source, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | os.O_NONBLOCK)
    try:
        before = os.fstat(fd)
        if not stat.S_ISREG(before.st_mode) or not 0 < before.st_size <= max_input_bytes:
            raise FormatError("input is not a bounded regular file")
        data = read_bounded(fd, max_input_bytes)
        if sha256(data) != expected_sha256:
            raise FormatError("input SHA-256 differs from the required pin")
        expanded, report = expand_bytes(data, max_output_bytes)
        os.lseek(fd, 0, os.SEEK_SET)
        after_digest = hashlib.sha256()
        # The first hash pins the exact input bytes, not the configured
        # maximum. Probe at most one byte past that size on the second pass.
        remaining = len(data)
        while remaining:
            chunk = os.read(fd, min(1024 * 1024, remaining))
            if not chunk:
                raise FormatError("input identity/content changed during preparation")
            remaining -= len(chunk)
            after_digest.update(chunk)
        if os.read(fd, 1):
            raise FormatError("input grew during verification")
        after = os.fstat(fd)
        if identity(before) != identity(after) or after_digest.hexdigest() != expected_sha256:
            raise FormatError("input identity/content changed during preparation")
        verify_source_identity(source, fd, identity(after))
        report.update(source_path=str(source), source_identity=identity(before),
                      source_unchanged_two_hash_passes=True,
                      output_filename="initrd.expanded.cpio")
        # A fresh private directory and exclusive file creates preserve previous
        # inputs/results. The manifest is the final receipt; partial IO failure
        # cannot leave a receipt claiming completion.
        destination.mkdir(mode=0o700)
        with (destination / "initrd.expanded.cpio").open("xb") as stream:
            stream.write(expanded)
            stream.flush()
            os.fsync(stream.fileno())
        saved = destination / "initrd.expanded.cpio"
        stored_hash = report["output_sha256"]
        stored_identity = verify_saved_output(saved, stored_hash, len(expanded))
        report["saved_output_verified"] = True
        pending = destination / ".manifest.pending"
        # A reader must never see a completion receipt before its write and
        # sync succeed. Publish atomically inside the fresh private directory.
        try:
            receipt_bytes = (json.dumps(report, indent=2) + "\n").encode("utf-8")
            with pending.open("xb") as stream:
                stream.write(receipt_bytes)
                stream.flush()
                os.fsync(stream.fileno())
            # The payload and receipt writes may take time. Recheck the open
            # file and its pathname immediately before publishing completion.
            verify_saved_output(saved, stored_hash, len(expanded), stored_identity)
            verify_source_identity(source, fd, identity(after))
            # The completion receipt itself must match the serialized
            # validated report, not just have been flushed successfully.
            verify_saved_output(pending, sha256(receipt_bytes), len(receipt_bytes))
            os.replace(pending, destination / "manifest.json")
        finally:
            pending.unlink(missing_ok=True)
        return report
    finally:
        os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--source-sha256", required=True)
    parser.add_argument("--output-dir", type=Path, required=True, help="must not already exist")
    parser.add_argument("--max-input-bytes", type=int, default=DEFAULT_BYTES)
    parser.add_argument("--max-output-bytes", type=int, default=DEFAULT_BYTES)
    args = parser.parse_args()
    if len(args.source_sha256) != 64 or any(c not in "0123456789abcdef" for c in args.source_sha256):
        parser.error("--source-sha256 must be 64 lowercase hexadecimal characters")
    try:
        report = prepare(args.source, args.output_dir, args.source_sha256,
                         args.max_input_bytes, args.max_output_bytes)
    except (FormatError, OSError) as exc:
        parser.exit(2, "initramfs preparation refused: " + str(exc) + "\n")
    print(json.dumps({k: report[k] for k in ("input_sha256", "output_sha256", "input_bytes",
                                           "output_bytes", "gzip_members", "saved_output_verified")}, indent=2))


if __name__ == "__main__":
    main()
