#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify AMD64-only A57 CI evidence without extracting or running it."""

import argparse
import hashlib
import io
from pathlib import Path
import re
import stat
import struct
import zipfile
import zlib

MAX_ZIP = 1024 * 1024
MAX_CONTENTS = 512 * 1024
OBJECT = "skrillex-preos-amd64-core.o"
CLOSED_OBJECT = "skrillex-preos-amd64-closed.o"
PAYLOADS = {
    OBJECT, "BUILD_INFO.txt", "ELF_HEADER.txt", "EXPORTS.txt", "UNDEFINED.txt",
    "SECTION_LAYOUT.txt", "RELOCATIONS.txt", "SOURCE_SCOPE.tsv",
}


def sha256(contents):
    return hashlib.sha256(contents).hexdigest()


def _verify_relocatable_header(obj, *, closed=False):
    phoff, = struct.unpack_from("<Q", obj, 32)
    ehsize, _, phnum = struct.unpack_from("<HHH", obj, 52)
    if ehsize != 64 or phoff != 0 or phnum != 0:
        profile = "closed " if closed else ""
        raise ValueError(f"invalid {profile}ELF header or program header table")


def _verify_closed_symbols(obj):
    """Check the bounded static symbol table as well as the CI text report."""
    _verify_relocatable_header(obj, closed=True)
    shoff, = struct.unpack_from("<Q", obj, 40)
    shentsize, shnum = struct.unpack_from("<HH", obj, 58)
    if (shentsize != 64 or not shnum or not 64 <= shoff <= len(obj) or
            shnum > (len(obj) - shoff) // shentsize):
        raise ValueError("closed ELF requires a bounded section table")

    def section(index):
        return struct.unpack_from("<IIQQQQIIQQ", obj, shoff + index * shentsize)

    def check_alignment(entry):
        alignment = entry[8]
        if alignment and alignment & (alignment - 1):
            raise ValueError("invalid closed ELF section alignment")

    if section(0)[1] != 0:  # The reserved first section must be SHT_NULL.
        raise ValueError("closed ELF requires a null first section")

    # No extended section count, string-table index or program header count
    # is supported in this bounded profile; their reserved carriers must be zero.
    if any(section(0)[5:8]):
        raise ValueError("unexpected closed ELF extended numbering fields")

    # All remaining reserved section-zero fields must be zero in this profile.
    if any(section(0)):
        raise ValueError("invalid closed ELF reserved first section fields")

    # SHN_UNDEF means there is no section-name table. Extended indexes are
    # outside this bounded diagnostic profile.
    shstrndx, = struct.unpack_from("<H", obj, 62)
    if shstrndx:
        if shstrndx >= shnum or section(shstrndx)[1] != 3:
            raise ValueError("invalid closed ELF section-name table index")
        names = section(shstrndx)
        check_alignment(names)
        names_offset, names_size = names[4:6]
        if (not 64 <= names_offset <= len(obj) or
                not 1 <= names_size <= len(obj) - names_offset or
                obj[names_offset] != 0 or obj[names_offset + names_size - 1] != 0):
            raise ValueError("invalid closed ELF section-name table bounds or terminators")
        if any(section(index)[0] >= names_size for index in range(shnum)):
            raise ValueError("closed ELF section name outside string table")
    elif any(section(index)[0] for index in range(1, shnum)):
        raise ValueError("closed ELF section name without string table")

    tables = [section(index) for index in range(1, shnum) if section(index)[1] == 2]
    if len(tables) != 1:
        raise ValueError("closed ELF requires one static symbol table")
    check_alignment(tables[0])
    _, _, _, _, offset, size, link, first_global, _, entsize = tables[0]
    if (entsize != 24 or size < 2 * entsize or size % entsize or
            not 64 <= offset <= len(obj) or size > len(obj) - offset):
        raise ValueError("invalid closed ELF symbol table bounds")
    if not 1 <= first_global <= size // entsize:
        raise ValueError("invalid closed ELF symbol binding boundary")
    if not 0 < link < shnum or section(link)[1] != 3:
        raise ValueError("closed ELF symbol table requires a string table")
    strings = section(link)
    check_alignment(strings)
    str_offset, str_size = strings[4:6]
    if (not 64 <= str_offset <= len(obj) or not 1 <= str_size <= len(obj) - str_offset or
            obj[str_offset] != 0 or obj[str_offset + str_size - 1] != 0):
        raise ValueError("invalid closed ELF symbol string table bounds or terminators")
    # A diagnostic must not interpret the same bytes as two different tables.
    ranges = [(shoff, shoff + shnum * shentsize),
              (offset, offset + size), (str_offset, str_offset + str_size)]
    if shstrndx and shstrndx != link:
        ranges.append((names_offset, names_offset + names_size))
    ranges.sort()
    if any(left[1] > right[0] for left, right in zip(ranges, ranges[1:])):
        raise ValueError("overlapping closed ELF tables")
    if any(obj[offset:offset + entsize]):
        raise ValueError("invalid closed ELF null symbol")
    for pos in range(offset + entsize, offset + size, entsize):
        local = obj[pos + 4] >> 4 == 0
        if local != ((pos - offset) // entsize < first_global):
            raise ValueError("invalid closed ELF symbol binding boundary")
        name, = struct.unpack_from("<I", obj, pos)
        if name >= str_size:
            raise ValueError("closed ELF symbol name outside string table")
        index, = struct.unpack_from("<H", obj, pos + 6)
        if index == 0:
            raise ValueError("closed ELF contains an undefined symbol")
        if index >= shnum and index not in (0xfff1, 0xfff2):  # ABS and COMMON
            raise ValueError("closed ELF contains an unsupported symbol section index")
        if index < shnum and section(index)[1] == 0:  # SHT_NULL is unused
            raise ValueError("closed ELF symbol references an unused section")
        if index < shnum:
            target = section(index)
            check_alignment(target)
            target_offset, target_size = target[4:6]
            # NOBITS reserves memory without occupying bytes in the object.
            if target[1] != 8 and (target_offset > len(obj) or
                    target_size > len(obj) - target_offset or
                    (target_size and target_offset < 64)):
                raise ValueError("invalid closed ELF referenced section bounds")
            # Distinct file-backed sections cannot alias the validated tables.
            if (target[1] not in (2, 8) and index not in (link, shstrndx) and target_size and
                    any(target_offset < end and start < target_offset + target_size
                        for start, end in ranges)):
                raise ValueError("closed ELF referenced section overlaps diagnostic table")
            # In ET_REL, ordinary object/function values are section-relative.
            if obj[pos + 4] & 0xf in (1, 2):  # STT_OBJECT / STT_FUNC
                value, extent = struct.unpack_from("<QQ", obj, pos + 8)
                if value > target_size or extent > target_size - value:
                    raise ValueError("invalid closed ELF symbol extent")


def check_extra_framing(extra, diagnostic):
    pos = 0
    while pos < len(extra):
        if len(extra) - pos < 4:
            raise ValueError(diagnostic)
        _, length = struct.unpack_from("<HH", extra, pos)
        pos += 4
        if length > len(extra) - pos:
            raise ValueError(diagnostic)
        pos += length


def check_local_extra(archive, offset, boundary):
    name_len, extra_len = struct.unpack_from("<HH", archive, offset + 26)
    pos = offset + 30 + name_len
    end = pos + extra_len
    if end > min(boundary, len(archive)):
        raise ValueError("invalid diagnostic ZIP local extra field")
    check_extra_framing(archive[pos:end], "invalid diagnostic ZIP local extra field")


def check_data_descriptor(archive, item, boundary):
    offset = item.header_offset
    compressed, uncompressed, name_len, extra_len = struct.unpack_from("<IIHH", archive, offset + 18)
    zip64 = (0xffffffff in (compressed, uncompressed) or
             max(item.compress_size, item.file_size) >= 0xffffffff)
    expected = struct.pack("<IQQ" if zip64 else "<III",
                           item.CRC, item.compress_size, item.file_size)
    start = offset + 30 + name_len + extra_len + item.compress_size
    end = min(boundary, len(archive))
    if start + len(expected) <= end:
        actual = archive[start:min(end, start + len(expected) + 4)]
        if actual.startswith(expected) or actual == b"PK\x07\x08" + expected:
            return
    raise ValueError("inconsistent diagnostic ZIP data descriptor")


def check_compression(item):
    # Only these methods have exact, bounded stream validation below.
    if item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
        raise ValueError("unsupported diagnostic ZIP compression method")


def check_stored_size(item):
    # Stored data has no compression transform: both sizes must agree.
    if item.compress_type == zipfile.ZIP_STORED and item.compress_size != item.file_size:
        raise ValueError("inconsistent diagnostic ZIP stored sizes")


def check_deflated_stream(archive, item, boundary):
    if item.compress_type != zipfile.ZIP_DEFLATED:
        return
    offset = item.header_offset
    name_len, extra_len = struct.unpack_from("<HH", archive, offset + 26)
    start = offset + 30 + name_len + extra_len
    end = start + item.compress_size
    if end > min(boundary, len(archive)):
        raise ValueError("invalid diagnostic ZIP DEFLATE stream bounds")
    decoder = zlib.decompressobj(-zlib.MAX_WBITS)
    try:
        decoded = decoder.decompress(archive[start:end], item.file_size + 1)
    except zlib.error as error:
        raise ValueError("invalid diagnostic ZIP DEFLATE stream") from error
    if (len(decoded) != item.file_size or not decoder.eof or
            decoder.unused_data or decoder.unconsumed_tail):
        raise ValueError("inconsistent diagnostic ZIP DEFLATE stream")


def verify(archive, expected_sha, source_head, *, built_commit=None, closed=False):
    object_name = CLOSED_OBJECT if closed else OBJECT
    payloads = (PAYLOADS - {OBJECT}) | {object_name}
    if not re.fullmatch(r"[0-9a-f]{64}", expected_sha):
        raise ValueError("expected ZIP SHA-256 must be 64 lowercase hex digits")
    if not re.fullmatch(r"[0-9a-f]{40}", source_head):
        raise ValueError("expected source head must be a full Git SHA")
    if built_commit is not None and not re.fullmatch(r"[0-9a-f]{40}", built_commit):
        raise ValueError("expected built commit must be a full Git SHA")
    if len(archive) > MAX_ZIP or sha256(archive) != expected_sha:
        raise ValueError("archive size or SHA-256 does not match")
    with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
        infos = bundle.infolist()
        members = payloads | {"SHA256SUMS"}
        # ZipInfo.filename can normalize the original spelling (e.g. truncate at NUL).
        if (len(infos) != len(members) or {i.orig_filename for i in infos} != members or
                any(i.orig_filename != i.filename for i in infos)):
            raise ValueError("unexpected or duplicate archive members")
        if sum(i.file_size for i in infos) > MAX_CONTENTS:
            raise ValueError("archive contents exceed the diagnostic size limit")
        offsets = sorted(item.header_offset for item in infos)
        boundaries = dict(zip(offsets, offsets[1:] + [bundle.start_dir]))
        for item in infos:
            check_compression(item)
            check_stored_size(item)
            # zipfile can ignore a trailing 1–3 bytes in central extra data.
            check_extra_framing(item.extra, "invalid diagnostic ZIP central extra field")
            if item.is_dir() or item.flag_bits & 1:
                raise ValueError("expected unencrypted diagnostic members")
            # ZIP names alone do not establish a regular-file entry. Permit
            # omitted Unix type bits, but reject explicitly nonregular types
            # and the DOS directory flag, even without a trailing slash.
            if (item.external_attr & 0x10 or
                    (item.create_system == 3 and
                     stat.S_IFMT(item.external_attr >> 16) not in (0, stat.S_IFREG))):
                raise ValueError("nonregular diagnostic member")
            # zipfile uses central-directory flags and method for decoding.
            # Refuse contradictory local headers even if the payload hashes match.
            offset = item.header_offset
            if (offset < 0 or offset + 30 > len(archive) or
                    archive[offset:offset + 4] != b"PK\x03\x04"):
                raise ValueError("invalid diagnostic ZIP local header")
            flags, method = struct.unpack_from("<HH", archive, offset + 6)
            if flags != item.flag_bits or method != item.compress_type:
                raise ValueError("inconsistent diagnostic ZIP local header")
            # Extra fields must be framed even without ZIP64 or with bit 3 set.
            check_local_extra(archive, offset, boundaries[offset])
            # When bit 3 is clear, the local CRC is authoritative too. ZIP64
            # changes size fields, not CRC. Streaming entries use a descriptor.
            if flags & 8:
                check_data_descriptor(archive, item, boundaries[offset])
            else:
                crc, = struct.unpack_from("<I", archive, offset + 14)
                if crc != item.CRC:
                    raise ValueError("inconsistent diagnostic ZIP local CRC")
                compressed, uncompressed, name_len, extra_len = struct.unpack_from("<IIHH", archive, offset + 18)
                expected = (item.file_size, item.compress_size)
                sizes = [uncompressed, compressed]
                if 0xffffffff in sizes:
                    pos = offset + 30 + name_len
                    end = pos + extra_len
                    if end > len(archive):
                        raise ValueError("invalid diagnostic ZIP64 local sizes")
                    found = False
                    while pos < end:
                        if end - pos < 4:
                            raise ValueError("invalid diagnostic ZIP64 local sizes")
                        tag, length = struct.unpack_from("<HH", archive, pos)
                        pos += 4
                        if length > end - pos:
                            raise ValueError("invalid diagnostic ZIP64 local sizes")
                        if tag == 1:
                            if found:
                                raise ValueError("invalid diagnostic ZIP64 local sizes")
                            found = True
                            cursor = pos
                            for index, size in enumerate(sizes):
                                if size == 0xffffffff:
                                    if cursor + 8 > pos + length:
                                        raise ValueError("invalid diagnostic ZIP64 local sizes")
                                    sizes[index], = struct.unpack_from("<Q", archive, cursor)
                                    cursor += 8
                        pos += length
                    if not found:
                        raise ValueError("invalid diagnostic ZIP64 local sizes")
                if tuple(sizes) != expected:
                    raise ValueError("inconsistent diagnostic ZIP local sizes")
            # zipfile can return a valid prefix without consuming an exact DEFLATE stream.
            check_deflated_stream(archive, item, boundaries[offset])
        hashes = {}
        for line in bundle.read("SHA256SUMS").decode("ascii").splitlines():
            match = re.fullmatch(r"([0-9a-f]{64})  ([A-Za-z0-9_.-]+)", line)
            if not match or match[2] in hashes:
                raise ValueError("invalid or duplicate checksum record")
            hashes[match[2]] = match[1]
        if hashes.keys() != payloads:
            raise ValueError("checksums must cover every diagnostic member")
        data = {}
        for name, digest in hashes.items():
            data[name] = bundle.read(name)
            if sha256(data[name]) != digest:
                raise ValueError(f"member SHA-256 mismatch: {name}")
    info = {}
    for line in data["BUILD_INFO.txt"].decode("utf-8").splitlines():
        key, sep, value = line.partition("=")
        if not sep or not re.fullmatch(r"[A-Z0-9_]+", key) or key in info:
            raise ValueError("invalid or duplicate build metadata")
        info[key] = value
    expected = {
        "SOURCE_HEAD": source_head, "TARGET": "cortex-a57",
        "CORE": "amd64-only-plain-ram" if closed else "amd64-only",
        "FORMAT": "ET_REL", "ENTRY": "NONE", "LINUX_HOST_WITNESS": "PASS",
        "HARDWARE": "NOT_RUN",
    }
    for key, value in expected.items():
        if info.get(key) != value:
            raise ValueError(f"unexpected build metadata: {key}")
    actual_built = info.get("BUILT_COMMIT", "")
    if not re.fullmatch(r"[0-9a-f]{40}", actual_built):
        raise ValueError("invalid build metadata: BUILT_COMMIT")
    if built_commit is not None and actual_built != built_commit:
        raise ValueError("unexpected build metadata: BUILT_COMMIT")
    if closed and data['UNDEFINED.txt'] != b'':
        raise ValueError("closed archive must have an empty UNDEFINED.txt report")
    obj = data[object_name]
    if (len(obj) < 64 or obj[:7] != b"\x7fELF\x02\x01\x01" or
            struct.unpack_from("<HHIQ", obj, 16) != (1, 183, 1, 0)):
        raise ValueError("expected an AArch64 ELF64 relocatable object with no entry")
    # AAELF64 section 5.2: AArch64 defines no processor-specific e_flags.
    if struct.unpack_from("<I", obj, 48)[0] != 0:
        raise ValueError("invalid AArch64 ELF flags: expected zero")
    if closed:
        _verify_closed_symbols(obj)
    else:
        _verify_relocatable_header(obj)
    return hashes[object_name]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zip", type=Path, metavar="ZIP")
    parser.add_argument("--sha256", required=True, help="expected ZIP hash from the CI run")
    parser.add_argument("--source-head", required=True, help="expected source head from the CI run")
    parser.add_argument("--built-commit", help="expected checked-out full Git SHA (optional)")
    parser.add_argument("--closed", action="store_true",
                        help="select the separate closed AMD64-only plain-RAM A57 archive")
    args = parser.parse_args()
    try:
        with args.zip.open("rb") as source:
            digest = verify(source.read(MAX_ZIP + 1), args.sha256, args.source_head,
                            built_commit=args.built_commit, closed=args.closed)
    except (OSError, ValueError, RuntimeError, NotImplementedError, zipfile.BadZipFile) as error:
        parser.exit(2, f"Diagnostic archive not verified: {error}\n")
    print(f"Verified A57 diagnostic object SHA-256: {digest}")
    print("CI archive only; no hardware, firmware authentication or boot claim.")


if __name__ == "__main__":
    main()
