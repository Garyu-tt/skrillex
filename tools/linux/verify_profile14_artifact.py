#!/usr/bin/env python3
"""Verify a downloaded profile-14 Actions artifact without extracting it."""
import argparse
import hashlib
import re
import stat
import struct
import sys
import zipfile
import zlib
from pathlib import Path

try:
    from lzma import LZMAError
except ImportError:
    LZMA_ERRORS = ()
else:
    LZMA_ERRORS = (LZMAError,)

MEMBERS = (
    "linux-direct-elf4.bin",
    "linux-direct-elf4.elf",
    "linux-direct-elf4.map",
    "SHA256SUMS.linux-direct.txt",
    "BUILD_INFO.txt",
)
MANIFEST = "SHA256SUMS.artifact"
IMAGE_BYTES = 2 * 1024 * 1024


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_end_record_disks(stream, member_count):
    # Match zipfile's EOCD search, but check disk fields it does not enforce.
    # The bounded tail includes the largest comment and fixed ZIP64 records.
    stream.seek(0, 2)
    stream.seek(max(0, stream.tell() - (65535 + 22 + 20 + 56)))
    tail = stream.read(65535 + 22 + 20 + 56)
    signature = b"PK\x05\x06"
    if tail[-22:-18] == signature and tail[-2:] == b"\0\0":
        end = len(tail) - 22
    else:
        end = tail.rfind(signature, max(0, len(tail) - (65535 + 22)))
    require(end >= 0 and end + 22 <= len(tail), "invalid ZIP end record")
    require(struct.unpack_from("<H", tail, end + 20)[0] == len(tail) - end - 22,
            "ZIP end record comment length mismatch")
    require(struct.unpack_from("<HH", tail, end + 4) == (0, 0),
            "ZIP end record disk mismatch")
    # A supported ZIP64 end record immediately precedes its locator.
    counts = struct.unpack_from("<HH", tail, end + 8)
    locator = end - 20
    if locator >= 0 and tail[locator:locator + 4] == b"PK\x06\x07":
        require(struct.unpack_from("<I", tail, locator + 4)[0] == 0
                and struct.unpack_from("<I", tail, locator + 16)[0] == 1,
                "ZIP end record disk mismatch")
        require(all(count in (member_count, 0xffff) for count in counts),
                "ZIP end record member count mismatch")
        record = locator - 56
        require(record >= 0 and tail[record:record + 4] == b"PK\x06\x06",
                "invalid ZIP64 end record")
        # Only the fixed 56-byte ZIP64 record layout is supported here.
        require(struct.unpack_from("<Q", tail, record + 4)[0] == 44,
                "ZIP64 end record size mismatch")
        # The fixed ZIP64 record follows the central directory. Offsets are
        # relative to the ZIP start, including when a prefix was prepended.
        directory_size, directory_offset = struct.unpack_from("<QQ", tail, record + 40)
        # Legacy fields may be saturated, but must not contradict ZIP64.
        legacy_size, legacy_offset = struct.unpack_from("<II", tail, end + 12)
        require(legacy_size in (directory_size, 0xffffffff)
                and legacy_offset in (directory_offset, 0xffffffff),
                "ZIP64 central directory fields mismatch")
        require(struct.unpack_from("<Q", tail, locator + 8)[0] == directory_offset + directory_size,
                "ZIP64 locator offset mismatch")
        require(struct.unpack_from("<II", tail, record + 16) == (0, 0),
                "ZIP end record disk mismatch")
        require(struct.unpack_from("<QQ", tail, record + 24) == (member_count, member_count),
                "ZIP end record member count mismatch")
    else:
        require(counts == (member_count, member_count), "ZIP end record member count mismatch")


def local_extra_fields(stream, header, item):
    name_length, extra_length = struct.unpack_from("<HH", header, 26)
    # All allowed Profile 14 names are ASCII. Verify every local name before
    # any payload decoding, rather than relying on ZipFile.open's late check.
    require(stream.read(name_length) == item.filename.encode("ascii"),
            "ZIP local member name mismatch")
    extra = stream.read(extra_length)
    require(len(extra) == extra_length, "invalid local ZIP extra field")
    seen_zip64 = False
    for kind, data in extra_fields(extra, "invalid local ZIP extra field"):
        if kind == 1:
            require(not seen_zip64, "invalid local ZIP64 sizes")
            seen_zip64 = True
        yield kind, data


def extra_fields(extra, message):
    offset = 0
    while offset < len(extra):
        require(len(extra) - offset >= 4, message)
        kind, length = struct.unpack_from("<HH", extra, offset)
        offset += 4
        require(length <= len(extra) - offset, message)
        yield kind, extra[offset:offset + length]
        offset += length


def check_data_descriptor(stream, item, header, boundary):
    # Bit 3 makes the descriptor authoritative for CRC and sizes, not the
    # placeholders in the local header. Accept signed and unsigned layouts.
    compressed, uncompressed = struct.unpack_from("<II", header, 18)
    zip64 = (0xffffffff in (compressed, uncompressed)
             or max(item.compress_size, item.file_size) >= 0xffffffff)
    expected = struct.pack("<IQQ" if zip64 else "<III",
                           item.CRC, item.compress_size, item.file_size)
    name_length, extra_length = struct.unpack_from("<HH", header, 26)
    start = item.header_offset + 30 + name_length + extra_length + item.compress_size
    require(start + len(expected) <= boundary, "ZIP data descriptor mismatch")
    stream.seek(start)
    actual = stream.read(min(boundary - start, len(expected) + 4))
    require(actual.startswith(expected) or actual == b"PK\x07\x08" + expected,
            "ZIP data descriptor mismatch")


def hash_member(archive, name):
    # zipfile can reach the compressed stream's EOF before the declared
    # uncompressed size, even when the decoded bytes have the expected CRC.
    sha = hashlib.sha256()
    count = 0
    with archive.open(name) as member:
        while chunk := member.read(128 * 1024):
            sha.update(chunk)
            count += len(chunk)
    require(count == archive.getinfo(name).file_size, "ZIP decoded size mismatch")
    return sha.hexdigest()


def check_deflate_stream(stream, item):
    # ZipExtFile clamps output to the declared size, so a matching prefix
    # CRC and digest do not prove the underlying DEFLATE stream is exact.
    stream.seek(item.header_offset + 26)
    name_length, extra_length = struct.unpack("<HH", stream.read(4))
    stream.seek(name_length + extra_length, 1)
    remaining = item.compress_size
    decoder = zlib.decompressobj(-15)
    count = 0
    while True:
        if decoder.unconsumed_tail:
            data = decoder.unconsumed_tail
        elif remaining:
            data = stream.read(min(remaining, 64 * 1024))
            require(data, "incomplete ZIP DEFLATE stream")
            remaining -= len(data)
        else:
            data = b""
        decoded = decoder.decompress(data, 128 * 1024)
        count += len(decoded)
        require(count <= item.file_size, "ZIP decoded size mismatch")
        if decoder.eof:
            require(not decoder.unused_data and not decoder.unconsumed_tail and not remaining,
                    "ZIP DEFLATE trailing data")
            break
        require(data or decoded, "incomplete ZIP DEFLATE stream")
    require(count == item.file_size, "ZIP decoded size mismatch")


def check_bzip2_stream(stream, item):
    # Import only when zipfile has already successfully read a BZIP2 member.
    import bz2

    stream.seek(item.header_offset + 26)
    name_length, extra_length = struct.unpack("<HH", stream.read(4))
    stream.seek(name_length + extra_length, 1)
    remaining = item.compress_size
    decoder = bz2.BZ2Decompressor()
    count = 0
    while True:
        if decoder.needs_input:
            require(remaining, "incomplete ZIP BZIP2 stream")
            data = stream.read(min(remaining, 64 * 1024))
            require(data, "incomplete ZIP BZIP2 stream")
            remaining -= len(data)
        else:
            data = b""
        decoded = decoder.decompress(data, max_length=128 * 1024)
        count += len(decoded)
        require(count <= item.file_size, "ZIP decoded size mismatch")
        if decoder.eof:
            require(not decoder.unused_data and not remaining, "ZIP BZIP2 trailing data")
            break
        require(data or decoded, "incomplete ZIP BZIP2 stream")
    require(count == item.file_size, "ZIP decoded size mismatch")


def check_lzma_stream(stream, item):
    # ZIP method 14 has a version/property header before the raw LZMA1 stream.
    # This check is for streams that advertise an end-of-stream marker (bit 1).
    import lzma

    stream.seek(item.header_offset + 26)
    name_length, extra_length = struct.unpack("<HH", stream.read(4))
    stream.seek(name_length + extra_length, 1)
    remaining = item.compress_size
    require(remaining >= 9, "incomplete ZIP LZMA stream")
    header = stream.read(4)
    require(len(header) == 4 and struct.unpack_from("<H", header, 2)[0] == 5,
            "invalid ZIP LZMA properties")
    properties = stream.read(5)
    require(len(properties) == 5, "incomplete ZIP LZMA stream")
    remaining -= 9
    decoder = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[
        lzma._decode_filter_properties(lzma.FILTER_LZMA1, properties)
    ])
    count = 0
    while True:
        if decoder.needs_input:
            require(remaining, "incomplete ZIP LZMA stream")
            data = stream.read(min(remaining, 64 * 1024))
            require(data, "incomplete ZIP LZMA stream")
            remaining -= len(data)
        else:
            data = b""
        decoded = decoder.decompress(data, max_length=128 * 1024)
        count += len(decoded)
        require(count <= item.file_size, "ZIP decoded size mismatch")
        if decoder.eof:
            require(not decoder.unused_data and not remaining, "ZIP LZMA trailing data")
            break
        require(data or decoded or decoder.needs_input, "incomplete ZIP LZMA stream")
    require(count == item.file_size, "ZIP decoded size mismatch")


def verify(path, archive_sha, source, run, attempt):
    require(re.fullmatch(r"[0-9a-f]{64}", archive_sha), "invalid expected archive SHA-256")
    require(re.fullmatch(r"[0-9a-f]{40}", source), "invalid expected checkout SHA")
    require(all(re.fullmatch(r"[1-9][0-9]*", value) for value in (run, attempt)),
            "invalid expected run or attempt")
    # The digest must come from the trusted Actions artifact record, not the ZIP.
    with path.open("rb") as stream:
        require(hashlib.file_digest(stream, "sha256").hexdigest() == archive_sha,
                "archive SHA-256 mismatch")
        stream.seek(0)
        with zipfile.ZipFile(stream) as archive:
            check_end_record_disks(stream, len(archive.infolist()))
            # ZipInfo normalizes names (including truncation at NUL). Reject aliases.
            require(all(item.orig_filename == item.filename for item in archive.infolist()),
                    "noncanonical ZIP member name")
            names = archive.namelist()
            require(len(names) == len(MEMBERS) + 1 and set(names) == set((*MEMBERS, MANIFEST)),
                    "unexpected or duplicate ZIP members")
            # Named payloads must be regular files, not explicit special entries.
            # Permit omitted Unix type bits and ordinary DOS file attributes.
            for item in archive.infolist():
                # An Actions artifact is one ZIP, not a split archive.
                require(item.volume == 0, "ZIP member starts on a nonzero disk")
                # Only methods with an explicit exact-stream validation path are supported.
                # A newer Python zipfile must not silently broaden the artifact profile.
                require(item.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED,
                                               zipfile.ZIP_BZIP2, zipfile.ZIP_LZMA),
                        "unsupported ZIP compression method")
                # STORED members are uncompressed; zipfile can truncate reads to file_size.
                require(item.compress_type != zipfile.ZIP_STORED or item.compress_size == item.file_size,
                        "ZIP STORED size mismatch")
                # zipfile may silently ignore trailing bytes shorter than a TLV header.
                seen_zip64 = False
                for kind, _ in extra_fields(item.extra, "invalid central ZIP extra field"):
                    if kind == 1:
                        require(not seen_zip64, "duplicate central ZIP64 extra field")
                        seen_zip64 = True
                # DOS directory and volume-label bits are incompatible with regular files.
                require(not (item.external_attr & 0x18), "nonregular ZIP member")
                if item.create_system == 3:
                    require(stat.S_IFMT(item.external_attr >> 16) in (0, stat.S_IFREG),
                            "nonregular ZIP member")
            offsets = sorted(item.header_offset for item in archive.infolist())
            boundaries = dict(zip(offsets, offsets[1:] + [archive.start_dir]))
            # zipfile uses the central method even when the local header disagrees.
            for item in archive.infolist():
                stream.seek(item.header_offset)
                header = stream.read(30)
                require(len(header) == 30 and header[:4] == b"PK\x03\x04",
                        "invalid local ZIP header")
                require(struct.unpack_from("<H", header, 8)[0] == item.compress_type,
                        "ZIP compression method mismatch")
                require(struct.unpack_from("<H", header, 6)[0] == item.flag_bits,
                        "ZIP flags mismatch")
                # No password is accepted; patched data and strong encryption are unsupported.
                # Diagnose disagreement first, regardless of which header contains the flag.
                require(not (item.flag_bits & 0x61), "unsupported ZIP member flags")
                # Reject unsupported LZMA framing before decoding any member.
                require(item.compress_type != zipfile.ZIP_LZMA or item.flag_bits & 2,
                        "ZIP LZMA end marker required")
                # Extra-field framing applies even without ZIP64 sizes and with bit 3.
                fields = local_extra_fields(stream, header, item)
                # Streaming entries use a descriptor rather than local placeholders.
                if item.flag_bits & 8:
                    for _ in fields:
                        pass
                    check_data_descriptor(stream, item, header, boundaries[item.header_offset])
                else:
                    require(struct.unpack_from("<I", header, 14)[0] == item.CRC,
                            "ZIP local CRC mismatch")
                    # Ordinary local sizes must agree with the central directory.
                    # A ZIP64 local extra field contains both sizes, in reverse order.
                    compressed, uncompressed = struct.unpack_from("<II", header, 18)
                    if 0xffffffff in (compressed, uncompressed):
                        sizes = None
                        for kind, data in fields:
                            if kind == 1:
                                require(sizes is None and len(data) == 16, "invalid local ZIP64 sizes")
                                sizes = struct.unpack("<QQ", data)
                        require(sizes == (item.file_size, item.compress_size), "ZIP local size mismatch")
                        if compressed == 0xffffffff:
                            compressed = sizes[1]
                        if uncompressed == 0xffffffff:
                            uncompressed = sizes[0]
                    else:
                        for _ in fields:
                            pass
                    require((compressed, uncompressed) == (item.compress_size, item.file_size),
                            "ZIP local size mismatch")
                    # Match ZipFile.open's overlap check before any member is decoded.
                    # Gaps/padding are permitted; the payload must fit its own range.
                    name_length, extra_length = struct.unpack_from("<HH", header, 26)
                    end = item.header_offset + 30 + name_length + extra_length + item.compress_size
                    require(end <= boundaries[item.header_offset], "ZIP member range overlap")
            require(archive.getinfo(MEMBERS[0]).file_size == IMAGE_BYTES, "wrong image size")
            for name in (MANIFEST, MEMBERS[3], MEMBERS[4]):
                require(archive.getinfo(name).file_size <= 4096, "oversized receipt or manifest")
            hashes = {}
            for name in MEMBERS:
                hashes[name] = hash_member(archive, name)
            manifest = "".join(f"{hashes[name]}  {name}\n" for name in MEMBERS).encode("ascii")
            saved_manifest = archive.read(MANIFEST)
            require(len(saved_manifest) == archive.getinfo(MANIFEST).file_size, "ZIP decoded size mismatch")
            require(saved_manifest == manifest, "artifact manifest mismatch")
            image_manifest = f"image-bytes {IMAGE_BYTES}\nimage-sha256 {hashes[MEMBERS[0]]}\n"
            require(archive.read(MEMBERS[3]) == image_manifest.encode("ascii"), "image manifest mismatch")
            receipt = archive.read(MEMBERS[4]).decode("utf-8")
            lines = receipt.split("\n")
            expected = [f"source_commit={source}", f"workflow_run={run}", f"run_attempt={attempt}"]
            require(len(lines) == 7 and lines[-1] == "" and lines[:3] == expected,
                    "receipt provenance mismatch")
            require(lines[3].startswith("compiler=") and len(lines[3]) > len("compiler=")
                    and lines[4] == "qualification=host-and-aarch64-diagnostics-only",
                    "invalid compiler or qualification")
            require(lines[5] in ("pinned_kernel_replay=passed",
                                 "pinned_kernel_replay=not-run-kernel-unavailable"),
                    "invalid replay outcome")
            # Preserve the existing CRC, digest and receipt gates first.
            for item in archive.infolist():
                if item.compress_type == zipfile.ZIP_DEFLATED:
                    check_deflate_stream(stream, item)
                elif item.compress_type == zipfile.ZIP_BZIP2:
                    check_bzip2_stream(stream, item)
                elif item.compress_type == zipfile.ZIP_LZMA:
                    check_lzma_stream(stream, item)
            return lines[5]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--archive-sha", required=True)
    parser.add_argument("--source", required=True, help="checkout SHA from Actions, not necessarily PR head")
    parser.add_argument("--run", required=True)
    parser.add_argument("--attempt", required=True)
    args = parser.parse_args()
    try:
        outcome = verify(args.archive, args.archive_sha, args.source, args.run, args.attempt)
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile, EOFError, NotImplementedError, zlib.error) + LZMA_ERRORS as error:
        print(f"Profile 14 artifact refused: {error}", file=sys.stderr)
        return 2
    print("Artifact integrity and recorded provenance verified; " + outcome)
    return 0


if __name__ == "__main__":
    sys.exit(main())
