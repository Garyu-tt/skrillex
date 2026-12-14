#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import io
from pathlib import Path
import struct
import sys
import unittest
import zipfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.verify_preos_archive import CLOSED_OBJECT, OBJECT, PAYLOADS, _verify_closed_symbols, sha256, verify

HEAD = "1" * 40
BUILT = "3" * 40


def elf_fixture(entry=0, *, with_symbols=False, undefined_symbol=False):
    obj = bytearray(64)
    obj[:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HHIQ", obj, 16, 1, 183, 1, entry)
    struct.pack_into("<H", obj, 52, 64)
    if not with_symbols:
        return obj
    # Three small, ordinary sections: text, symbol strings and static symbols.
    text = bytes(4)
    strings = b"\x00fixture\x00"
    symbols = bytes(24) + struct.pack("<IBBHQQ", 1, 0x11, 0, 0 if undefined_symbol else 1, 0, 0)
    text_off = len(obj)
    str_off = text_off + len(text)
    sym_off = str_off + len(strings)
    shoff = sym_off + len(symbols)
    obj.extend(text + strings + symbols + bytes(64))
    fmt = "<IIQQQQIIQQ"
    obj.extend(struct.pack(fmt, 0, 1, 6, 0, text_off, len(text), 0, 0, 4, 0))
    obj.extend(struct.pack(fmt, 0, 3, 0, 0, str_off, len(strings), 0, 0, 1, 0))
    obj.extend(struct.pack(fmt, 0, 2, 0, 0, sym_off, len(symbols), 2, 1, 1, 24))
    struct.pack_into("<Q", obj, 40, shoff)
    struct.pack_into("<HH", obj, 58, 64, 4)
    return obj


def fixture(entry=0, change_report=False, source=HEAD, built=BUILT, *,
            closed=False, undefined=b'', core=None, object_override=None):
    obj = elf_fixture(entry, with_symbols=closed) if object_override is None else object_override
    object_name = CLOSED_OBJECT if closed else OBJECT
    files = {name: b"diagnostic fixture\n" for name in (PAYLOADS - {OBJECT}) | {object_name}}
    files[object_name] = bytes(obj)
    if closed:
        files["UNDEFINED.txt"] = undefined
    if core is None:
        core = "amd64-only-plain-ram" if closed else "amd64-only"
    files["BUILD_INFO.txt"] = (
        f"SOURCE_HEAD={source}\nTARGET=cortex-a57\nCORE={core}\nFORMAT=ET_REL\n"
        "ENTRY=NONE\nLINUX_HOST_WITNESS=PASS\nHARDWARE=NOT_RUN\n"
    ).encode()
    if built is not None:
        files["BUILD_INFO.txt"] += f"BUILT_COMMIT={built}\n".encode()
    files["SHA256SUMS"] = "".join(
        f"{sha256(value)}  {name}\n" for name, value in sorted(files.items())
    ).encode()
    if change_report:
        files["RELOCATIONS.txt"] = b"changed text\n"
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, "w") as archive:
        for name, value in files.items():
            archive.writestr(name, value)
    return stream.getvalue(), sha256(files[object_name])


class VerifyPreOSArchive(unittest.TestCase):
    def test_both_profiles_only_accept_bounded_compression_methods(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED,
                           zipfile.ZIP_BZIP2, zipfile.ZIP_LZMA):
                for target in files:
                    with self.subTest(closed=closed, method=method, target=target):
                        stream = io.BytesIO()
                        with zipfile.ZipFile(stream, "w") as bundle:
                            for name, data in files.items():
                                bundle.writestr(name, data, compress_type=method if name == target
                                                else zipfile.ZIP_STORED)
                        archive = stream.getvalue()
                        if method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                            self.assertEqual(verify(archive, sha256(archive), HEAD,
                                                    built_commit=BUILT, closed=closed), digest)
                        else:
                            with self.assertRaisesRegex(ValueError, "unsupported diagnostic ZIP compression method"):
                                verify(archive, sha256(archive), HEAD, built_commit=BUILT,
                                       closed=closed)

    def test_both_profiles_require_exact_deflate_stream(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}

            def make(target, suffix=b""):
                stream = io.BytesIO()
                with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_DEFLATED) as bundle:
                    for name, data in files.items():
                        if name != target:
                            bundle.writestr(name, data)
                    bundle.writestr(target, files[target] + suffix)
                return bytearray(stream.getvalue())

            def locate(data, target):
                with zipfile.ZipFile(io.BytesIO(data)) as bundle:
                    item = bundle.getinfo(target)
                    start = cursor = bundle.start_dir
                    for entry in bundle.infolist():
                        if entry.filename == target:
                            break
                        nl, el, cl = struct.unpack_from("<HHH", data, cursor + 28)
                        cursor += 46 + nl + el + cl
                    return item, start, cursor

            for target, payload in files.items():
                valid = make(target)
                self.assertEqual(verify(valid, sha256(valid), HEAD,
                                        built_commit=BUILT, closed=closed), digest)
                for kind in ("output", "trailing", "truncated"):
                    with self.subTest(closed=closed, target=target, kind=kind):
                        if kind == "output":
                            damaged = make(target, b"hidden suffix")
                            item, _, cursor = locate(damaged, target)
                            crc = zlib.crc32(payload)
                            struct.pack_into("<I", damaged, item.header_offset + 14, crc)
                            struct.pack_into("<I", damaged, item.header_offset + 22, len(payload))
                            struct.pack_into("<I", damaged, cursor + 16, crc)
                            struct.pack_into("<I", damaged, cursor + 24, len(payload))
                        else:
                            damaged = bytearray(valid)
                            item, start, cursor = locate(damaged, target)
                            # Target is the last local entry; only central offsets move.
                            if kind == "trailing":
                                suffix = b"junk"
                                delta = len(suffix)
                                damaged[start:start] = suffix
                            else:
                                delta = -1
                                del damaged[start-1:start]
                            struct.pack_into("<I", damaged, item.header_offset + 18,
                                             item.compress_size + delta)
                            struct.pack_into("<I", damaged, cursor + delta + 20,
                                             item.compress_size + delta)
                            struct.pack_into("<I", damaged, len(damaged) - 6, start + delta)
                        if kind != "truncated":
                            with zipfile.ZipFile(io.BytesIO(damaged)) as bundle:
                                self.assertEqual(bundle.read(target), payload)
                        with self.assertRaisesRegex(ValueError, "diagnostic ZIP DEFLATE stream"):
                            verify(damaged, sha256(damaged), HEAD, built_commit=BUILT, closed=closed)

    def test_both_profiles_reject_hidden_suffix_in_stored_members(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for target, payload in files.items():
                for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                    stream = io.BytesIO()
                    with zipfile.ZipFile(stream, "w", compression=method) as bundle:
                        for name, data in files.items():
                            suffix = (b"hidden suffix" if name == target and
                                      method == zipfile.ZIP_STORED else b"")
                            bundle.writestr(name, data + suffix)
                    damaged = bytearray(stream.getvalue())
                    with zipfile.ZipFile(io.BytesIO(damaged)) as bundle:
                        item = bundle.getinfo(target)
                        cursor = bundle.start_dir
                        for entry in bundle.infolist():
                            if entry.filename == target:
                                break
                            nl, el, cl = struct.unpack_from("<HHH", damaged, cursor + 28)
                            cursor += 46 + nl + el + cl
                    with self.subTest(closed=closed, member=target, method=method):
                        if method == zipfile.ZIP_DEFLATED:
                            self.assertEqual(verify(damaged, sha256(damaged), HEAD,
                                                    built_commit=BUILT, closed=closed), digest)
                            continue
                        # Keep both header CRCs and decoded lengths consistent with
                        # the original prefix; compressed length still covers the suffix.
                        crc = zlib.crc32(payload)
                        struct.pack_into("<I", damaged, item.header_offset + 14, crc)
                        struct.pack_into("<I", damaged, item.header_offset + 22, len(payload))
                        struct.pack_into("<I", damaged, cursor + 16, crc)
                        struct.pack_into("<I", damaged, cursor + 24, len(payload))
                        with zipfile.ZipFile(io.BytesIO(damaged)) as bundle:
                            self.assertEqual(bundle.read(target), payload)
                        with self.assertRaisesRegex(ValueError, "inconsistent diagnostic ZIP stored sizes"):
                            verify(damaged, sha256(damaged), HEAD, built_commit=BUILT, closed=closed)

    def test_both_profiles_require_central_extra_framing(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                for prefix in (b"", struct.pack("<HH", 0xbeef, 0)):
                    stream = io.BytesIO()
                    with zipfile.ZipFile(stream, "w") as bundle:
                        for name, data in files.items():
                            info = zipfile.ZipInfo(name)
                            info.compress_type = method
                            info.extra = prefix + struct.pack("<HH", 0xcafe, 8) + b"\xff" * 8
                            bundle.writestr(info, data)
                    raw = stream.getvalue()
                    self.assertEqual(verify(raw, sha256(raw), HEAD,
                                            built_commit=BUILT, closed=closed), digest)
                    with zipfile.ZipFile(io.BytesIO(raw)) as bundle:
                        cursor = bundle.start_dir
                        for item in bundle.infolist():
                            self.assertEqual(raw[cursor:cursor + 4], b"PK\x01\x02")
                            nl, el, cl = struct.unpack_from("<HHH", raw, cursor + 28)
                            start = cursor + 46 + nl + len(prefix)
                            self.assertEqual(struct.unpack_from("<HH", raw, start), (0xcafe, 8))
                            for leftover in (1, 2, 3):
                                with self.subTest(closed=closed, method=method,
                                                  prefix=bool(prefix), member=item.filename,
                                                  leftover=leftover):
                                    damaged = bytearray(raw)
                                    struct.pack_into("<H", damaged, start + 2, 8 - leftover)
                                    with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                        self.assertEqual(read.read(item.filename), files[item.filename])
                                    with self.assertRaisesRegex(
                                            ValueError, "invalid diagnostic ZIP central extra field"):
                                        verify(damaged, sha256(damaged), HEAD,
                                               built_commit=BUILT, closed=closed)
                            cursor += 46 + nl + el + cl

    def test_both_profiles_require_local_extra_framing(self):
        class NonSeekable(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation("seek")

        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for streaming in (False, True):
                for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                    for force_zip64 in (False, True):
                        stream = NonSeekable() if streaming else io.BytesIO()
                        with zipfile.ZipFile(stream, "w") as bundle:
                            for name, data in files.items():
                                info = zipfile.ZipInfo(name)
                                info.compress_type = method
                                info.extra = struct.pack("<HH", 0xcafe, 8) + b"\xff" * 8
                                with bundle.open(info, "w", force_zip64=force_zip64) as member:
                                    member.write(data)
                        raw = stream.getvalue()
                        self.assertEqual(verify(raw, sha256(raw), HEAD,
                                                built_commit=BUILT, closed=closed), digest)
                        with zipfile.ZipFile(io.BytesIO(raw)) as bundle:
                            for item in bundle.infolist():
                                self.assertEqual(bool(item.flag_bits & 8), streaming)
                                offset = item.header_offset
                                start = offset + 30 + struct.unpack_from("<H", raw, offset + 26)[0]
                                self.assertEqual(struct.unpack_from("<HH", raw, start), (0xcafe, 8))
                                for length in (7, 65535):
                                    with self.subTest(closed=closed, streaming=streaming,
                                                      method=method, zip64=force_zip64,
                                                      member=item.filename, length=length):
                                        damaged = bytearray(raw)
                                        struct.pack_into("<H", damaged, start + 2, length)
                                        with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                            self.assertEqual(read.read(item.filename), files[item.filename])
                                        with self.assertRaisesRegex(
                                                ValueError, "invalid diagnostic ZIP local extra field"):
                                            verify(damaged, sha256(damaged), HEAD,
                                                   built_commit=BUILT, closed=closed)

    def test_both_profiles_require_streaming_data_descriptors(self):
        class NonSeekable(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation("seek")

        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for compression in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                for force_zip64 in (False, True):
                    stream = NonSeekable()
                    with zipfile.ZipFile(stream, "w", compression=compression) as bundle:
                        for name, data in files.items():
                            with bundle.open(name, "w", force_zip64=force_zip64) as member:
                                member.write(data)
                    raw = stream.getvalue()
                    unsigned = bytearray(raw)
                    starts = []
                    with zipfile.ZipFile(io.BytesIO(raw)) as bundle:
                        for item in bundle.infolist():
                            self.assertTrue(item.flag_bits & 8)
                            nl, el = struct.unpack_from("<HH", raw, item.header_offset + 26)
                            start = item.header_offset + 30 + nl + el + item.compress_size
                            self.assertEqual(raw[start:start + 4], b"PK\x07\x08")
                            width = 8 if force_zip64 else 4
                            length = 4 + 2 * width
                            # Preserve offsets while removing the optional signature.
                            unsigned[start:start + length] = raw[start + 4:start + 4 + length]
                            unsigned[start + length:start + length + 4] = bytes(4)
                            starts.append((item.filename, start, width))
                    for source, skip in ((raw, 4), (unsigned, 0)):
                        self.assertEqual(verify(source, sha256(source), HEAD,
                                                built_commit=BUILT, closed=closed), digest)
                        for name, start, width in starts:
                            size_fmt = "<Q" if width == 8 else "<I"
                            for pos, fmt in ((start + skip, "<I"),
                                             (start + skip + 4, size_fmt),
                                             (start + skip + 4 + width, size_fmt)):
                                for bit in (1, 1 << (struct.calcsize(fmt) * 8 - 1)):
                                    with self.subTest(closed=closed, compression=compression,
                                                      zip64=force_zip64, signed=bool(skip),
                                                      member=name, pos=pos, bit=bit):
                                        damaged = bytearray(source)
                                        value, = struct.unpack_from(fmt, damaged, pos)
                                        struct.pack_into(fmt, damaged, pos, value ^ bit)
                                        with zipfile.ZipFile(io.BytesIO(damaged)) as bundle:
                                            self.assertEqual(bundle.read(name), files[name])
                                        with self.assertRaisesRegex(
                                                ValueError, "inconsistent diagnostic ZIP data descriptor"):
                                            verify(damaged, sha256(damaged), HEAD,
                                                   built_commit=BUILT, closed=closed)

    def test_both_profiles_require_non_descriptor_local_sizes(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for compression in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                for force_zip64 in (False, True):
                    stream = io.BytesIO()
                    with zipfile.ZipFile(stream, "w", compression=compression) as bundle:
                        for name, data in files.items():
                            with bundle.open(name, "w", force_zip64=force_zip64) as member:
                                member.write(data)
                    archive = stream.getvalue()
                    self.assertEqual(verify(archive, sha256(archive), HEAD,
                                            built_commit=BUILT, closed=closed), digest)
                    with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
                        for item in bundle.infolist():
                            self.assertFalse(item.flag_bits & 8)
                            offset = item.header_offset
                            if force_zip64:
                                name_len, = struct.unpack_from("<H", archive, offset + 26)
                                extra = offset + 30 + name_len
                                self.assertEqual(struct.unpack_from("<HH", archive, extra), (1, 16))
                                fields = ((extra + 4, "<Q"), (extra + 12, "<Q"))
                            else:
                                fields = ((offset + 18, "<I"), (offset + 22, "<I"))
                            for pos, fmt in fields:
                                with self.subTest(closed=closed, compression=compression,
                                                  zip64=force_zip64, member=item.filename, pos=pos):
                                    damaged = bytearray(archive)
                                    value, = struct.unpack_from(fmt, damaged, pos)
                                    struct.pack_into(fmt, damaged, pos, value ^ 1)
                                    with self.assertRaisesRegex(
                                            ValueError, "inconsistent diagnostic ZIP local sizes"):
                                        verify(damaged, sha256(damaged), HEAD,
                                               built_commit=BUILT, closed=closed)

    def test_both_profiles_require_local_crc_without_data_descriptor(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for compression in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                stream = io.BytesIO()
                with zipfile.ZipFile(stream, "w", compression=compression) as bundle:
                    for name, data in files.items():
                        # Exercise small ZIP64 local headers as well.
                        with bundle.open(name, "w", force_zip64=True) as member:
                            member.write(data)
                archive = stream.getvalue()
                self.assertEqual(verify(archive, sha256(archive), HEAD,
                                        built_commit=BUILT, closed=closed), digest)
                with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
                    for item in bundle.infolist():
                        with self.subTest(closed=closed, compression=compression,
                                          name=item.filename):
                            self.assertFalse(item.flag_bits & 8)
                            damaged = bytearray(archive)
                            struct.pack_into("<I", damaged, item.header_offset + 14,
                                             item.CRC ^ 1)
                            with self.assertRaisesRegex(
                                    ValueError, "inconsistent diagnostic ZIP local CRC"):
                                verify(damaged, sha256(damaged), HEAD,
                                       built_commit=BUILT, closed=closed)

    def test_both_profiles_require_consistent_local_zip_headers(self):
        class NonSeekable(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation("seek")

        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                for stream in (io.BytesIO(), NonSeekable()):
                    with zipfile.ZipFile(stream, "w", compression=method) as bundle:
                        for name, data in files.items():
                            bundle.writestr(name, data)
                    archive = stream.getvalue()
                    self.assertEqual(verify(archive, sha256(archive), HEAD,
                                            built_commit=BUILT, closed=closed), digest)
                    if isinstance(stream, NonSeekable):
                        continue
                    with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
                        for item in bundle.infolist():
                            other_method = (zipfile.ZIP_DEFLATED if method == zipfile.ZIP_STORED
                                            else zipfile.ZIP_STORED)
                            for offset, value in ((6, item.flag_bits ^ 1),
                                                  (6, item.flag_bits ^ 8),
                                                  (8, other_method)):
                                with self.subTest(closed=closed, method=method,
                                                  name=item.filename, offset=offset, value=value):
                                    damaged = bytearray(archive)
                                    struct.pack_into("<H", damaged, item.header_offset + offset, value)
                                    with self.assertRaisesRegex(
                                            ValueError, "inconsistent diagnostic ZIP local header"):
                                        verify(damaged, sha256(damaged), HEAD,
                                               built_commit=BUILT, closed=closed)

    def test_both_profiles_reject_explicit_nonregular_zip_members(self):
        import stat

        accepted = ((3, 0o600 << 16), (3, (stat.S_IFREG | 0o644) << 16),
                    (0, 0x20))
        rejected = tuple((3, (kind | 0o644) << 16) for kind in (
            stat.S_IFLNK, stat.S_IFDIR, stat.S_IFIFO, stat.S_IFSOCK,
            stat.S_IFCHR, stat.S_IFBLK)) + ((0, 0x10), (3, 0x10))
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for target in sorted(files):
                for system, attr in accepted + rejected:
                    with self.subTest(closed=closed, target=target, system=system, attr=attr):
                        stream = io.BytesIO()
                        with zipfile.ZipFile(stream, "w") as bundle:
                            for name, data in files.items():
                                info = zipfile.ZipInfo(name)
                                if name == target:
                                    info.create_system = system
                                    info.external_attr = attr
                                bundle.writestr(info, data)
                        archive = stream.getvalue()
                        if (system, attr) in accepted:
                            self.assertEqual(verify(archive, sha256(archive), HEAD,
                                                    built_commit=BUILT, closed=closed), digest)
                        else:
                            with self.assertRaisesRegex(ValueError, "nonregular diagnostic member"):
                                verify(archive, sha256(archive), HEAD,
                                       built_commit=BUILT, closed=closed)

    def test_both_profiles_reject_normalized_archive_member_names(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            self.assertEqual(verify(original, sha256(original), HEAD,
                                    built_commit=BUILT, closed=closed), digest)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            for altered in sorted(files):
                with self.subTest(closed=closed, altered=altered):
                    stream = io.BytesIO()
                    with zipfile.ZipFile(stream, "w") as bundle:
                        for name, content in files.items():
                            info = zipfile.ZipInfo(name)
                            if name == altered:
                                # Assign after construction: ZipInfo truncates NUL on init.
                                info.filename = name + "\x00suffix"
                            bundle.writestr(info, content)
                    archive = stream.getvalue()
                    with zipfile.ZipFile(io.BytesIO(archive)) as bundle:
                        self.assertEqual(bundle.getinfo(altered).orig_filename,
                                         altered + "\x00suffix")
                    with self.assertRaisesRegex(ValueError, "unexpected or duplicate archive members"):
                        verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=closed)

    def test_both_profiles_require_exact_member_multiset(self):
        import warnings

        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                entries = [(name, source.read(name)) for name in sorted(source.namelist())]
            # A reordered valid archive is still valid; ordering is not a requirement.
            stream = io.BytesIO()
            with zipfile.ZipFile(stream, "w") as bundle:
                for name, content in reversed(entries):
                    bundle.writestr(name, content)
            archive = stream.getvalue()
            self.assertEqual(verify(archive, sha256(archive), HEAD,
                                    built_commit=BUILT, closed=closed), digest)
            for index, (name, content) in enumerate(entries):
                others = entries[:index] + entries[index + 1:]
                for case, malformed in (
                    ("extra duplicate", entries + [(name, content)]),
                    ("missing", others),
                    ("renamed", others + [("unexpected.txt", content)]),
                    ("duplicate replacement", others + [others[0]]),
                ):
                    with self.subTest(closed=closed, member=name, case=case):
                        stream = io.BytesIO()
                        with warnings.catch_warnings():
                            warnings.filterwarnings("ignore", message="Duplicate name:", category=UserWarning)
                            with zipfile.ZipFile(stream, "w") as bundle:
                                for member, data in malformed:
                                    bundle.writestr(member, data)
                        archive = stream.getvalue()
                        with self.assertRaisesRegex(ValueError, "unexpected or duplicate archive members"):
                            verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=closed)

    def test_both_profiles_require_exact_checksum_records(self):
        for closed in (False, True):
            original, digest = fixture(closed=closed)
            with zipfile.ZipFile(io.BytesIO(original)) as source:
                files = {name: source.read(name) for name in source.namelist()}
            records = files["SHA256SUMS"].decode("ascii").splitlines()

            def repack(lines):
                stream = io.BytesIO()
                with zipfile.ZipFile(stream, "w") as bundle:
                    for name, data in files.items():
                        if name == "SHA256SUMS":
                            data = ("\n".join(lines) + "\n").encode("ascii")
                        bundle.writestr(name, data)
                return stream.getvalue()

            # Record ordering is immaterial; the exact coverage and hashes are not.
            archive = repack(list(reversed(records)))
            self.assertEqual(verify(archive, sha256(archive), HEAD,
                                    built_commit=BUILT, closed=closed), digest)
            for index, record in enumerate(records):
                others = records[:index] + records[index + 1:]
                checksum, name = record.split("  ", 1)
                wrong = ("1" if checksum[0] == "0" else "0") + checksum[1:]
                for case, lines, error in (
                    ("duplicate", records + [record], "invalid or duplicate checksum record"),
                    ("missing", others, "checksums must cover every diagnostic member"),
                    ("wrong hash", others + [wrong + "  " + name], "member SHA-256 mismatch"),
                ):
                    with self.subTest(closed=closed, name=name, case=case):
                        archive = repack(lines)
                        with self.assertRaisesRegex(ValueError, error):
                            verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=closed)
            archive = repack(records + ["0" * 64 + "  unexpected.txt"])
            with self.assertRaisesRegex(ValueError, "checksums must cover every diagnostic member"):
                verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=closed)

    def test_both_profiles_require_elf_header_and_no_program_table(self):
        for closed in (False, True):
            for ehsize, phoff, phnum in ((64, 0, 0), (0, 0, 0), (63, 0, 0),
                                        (65, 0, 0), (64, 64, 0), (64, 0, 1),
                                        (64, 2**64 - 1, 0), (64, 0, 0xffff)):
                with self.subTest(closed=closed, ehsize=ehsize, phoff=phoff, phnum=phnum):
                    obj = elf_fixture(with_symbols=closed)
                    struct.pack_into("<Q", obj, 32, phoff)
                    struct.pack_into("<H", obj, 52, ehsize)
                    struct.pack_into("<H", obj, 56, phnum)
                    archive, digest = fixture(closed=closed, object_override=obj)
                    if (ehsize, phoff, phnum) == (64, 0, 0):
                        self.assertEqual(verify(archive, sha256(archive), HEAD,
                                                built_commit=BUILT, closed=closed), digest)
                    else:
                        with self.assertRaisesRegex(ValueError, "ELF header or program header table"):
                            verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=closed)

    def test_aarch64_elf_flags_must_be_zero_in_both_profiles(self):
        for closed in (False, True):
            for flags in (0, 1, 0x80000000, 0xffffffff):
                with self.subTest(closed=closed, flags=flags):
                    obj = elf_fixture(with_symbols=closed)
                    struct.pack_into("<I", obj, 48, flags)
                    archive, digest = fixture(closed=closed, object_override=obj)
                    if flags:
                        with self.assertRaisesRegex(ValueError, "AArch64 ELF flags"):
                            verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=closed)
                    else:
                        self.assertEqual(verify(archive, sha256(archive), HEAD,
                                                built_commit=BUILT, closed=closed), digest)

    def test_good(self):
        archive, digest = fixture()
        self.assertEqual(verify(archive, sha256(archive), HEAD), digest)

    def test_outer_hash(self):
        archive, _ = fixture()
        with self.assertRaisesRegex(ValueError, "archive size or SHA-256"):
            verify(archive, "0" * 64, HEAD)

    def test_source_head(self):
        archive, _ = fixture(source="2" * 40)
        with self.assertRaisesRegex(ValueError, "SOURCE_HEAD"):
            verify(archive, sha256(archive), HEAD)

    def test_report_hash(self):
        archive, _ = fixture(change_report=True)
        with self.assertRaisesRegex(ValueError, "member SHA-256 mismatch"):
            verify(archive, sha256(archive), HEAD)

    def test_expected_build_commit(self):
        archive, digest = fixture()
        self.assertEqual(verify(archive, sha256(archive), HEAD, built_commit=BUILT), digest)
        with self.assertRaisesRegex(ValueError, "unexpected build metadata: BUILT_COMMIT"):
            verify(archive, sha256(archive), HEAD, built_commit=HEAD)

    def test_build_commit_required_in_receipt(self):
        archive, _ = fixture(built=None)
        with self.assertRaisesRegex(ValueError, "invalid build metadata: BUILT_COMMIT"):
            verify(archive, sha256(archive), HEAD)

    def test_entry_must_be_zero(self):
        archive, _ = fixture(entry=1)
        with self.assertRaisesRegex(ValueError, "with no entry"):
            verify(archive, sha256(archive), HEAD)


    def test_closed_requires_explicit_profile(self):
        archive, digest = fixture(closed=True)
        self.assertEqual(verify(archive, sha256(archive), HEAD,
                                built_commit=BUILT, closed=True), digest)
        with self.assertRaisesRegex(ValueError, "unexpected or duplicate archive members"):
            verify(archive, sha256(archive), HEAD)

    def test_regular_does_not_pass_closed_profile(self):
        archive, _ = fixture()
        with self.assertRaisesRegex(ValueError, "unexpected or duplicate archive members"):
            verify(archive, sha256(archive), HEAD, closed=True)

    def test_closed_requires_empty_undefined_report(self):
        archive, _ = fixture(closed=True, undefined=b'memcpy\n')
        with self.assertRaisesRegex(ValueError, "empty UNDEFINED.txt"):
            verify(archive, sha256(archive), HEAD, closed=True)

    def test_closed_requires_canonical_elf_header_and_no_program_table(self):
        for ehsize, phoff, phnum in ((0, 0, 0), (63, 0, 0), (65, 0, 0),
                                     (64, 64, 0), (64, 0, 1), (64, 64, 1),
                                     (64, 0, 0xffff)):
            with self.subTest(ehsize=ehsize, phoff=phoff, phnum=phnum):
                obj = elf_fixture(with_symbols=True)
                struct.pack_into("<H", obj, 52, ehsize)
                struct.pack_into("<Q", obj, 32, phoff)
                struct.pack_into("<H", obj, 56, phnum)
                with self.assertRaisesRegex(ValueError, "closed ELF header or program header table"):
                    _verify_closed_symbols(obj)
        _verify_closed_symbols(elf_fixture(with_symbols=True))

    def test_closed_section_name_table_index(self):
        for index in (0, 2, 1, 3, 4, 0xffff):
            with self.subTest(index=index):
                obj = elf_fixture(with_symbols=True)
                struct.pack_into("<H", obj, 62, index)
                if index in (0, 2):
                    _verify_closed_symbols(obj)
                else:
                    with self.assertRaisesRegex(ValueError, "section-name table index"):
                        _verify_closed_symbols(obj)

    def test_closed_absent_section_name_table_requires_zero_offsets(self):
        for index in (1, 2, 3):
            for name in (1, 0xffffffff):
                with self.subTest(index=index, name=name):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    struct.pack_into("<I", obj, shoff + index * 64, name)
                    with self.assertRaisesRegex(ValueError, "section name without string table"):
                        _verify_closed_symbols(obj)
        _verify_closed_symbols(elf_fixture(with_symbols=True))
        obj = elf_fixture(with_symbols=True)
        shoff, = struct.unpack_from("<Q", obj, 40)
        struct.pack_into("<H", obj, 62, 2)
        struct.pack_into("<I", obj, shoff + 64, 1)
        _verify_closed_symbols(obj)

    def test_closed_archive_checks_section_names_after_hashes_match(self):
        for index in (1, 2, 3):
            for name in (1, 0xffffffff):
                with self.subTest(index=index, name=name):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    struct.pack_into("<I", obj, shoff + index * 64, name)
                    archive, _ = fixture(closed=True, object_override=obj)
                    with self.assertRaisesRegex(ValueError, "section name without string table"):
                        verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=True)
        for named in (False, True):
            with self.subTest(named=named):
                obj = elf_fixture(with_symbols=True)
                if named:
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    struct.pack_into("<H", obj, 62, 2)
                    struct.pack_into("<I", obj, shoff + 64, 1)
                archive, digest = fixture(closed=True, object_override=obj)
                self.assertEqual(verify(archive, sha256(archive), HEAD,
                                        built_commit=BUILT, closed=True), digest)

    def test_closed_archive_checks_symbol_table_despite_empty_undefined_report(self):
        # A correct ZIP digest and an empty report cannot replace ELF inspection.
        for binding in (0, 1, 2):  # local, global, weak
            for undefined in (False, True):
                with self.subTest(binding=binding, undefined=undefined):
                    obj = elf_fixture(with_symbols=True, undefined_symbol=undefined)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    symoff, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                    obj[symoff + 24 + 4] = (binding << 4) | 1
                    struct.pack_into("<I", obj, shoff + 192 + 44, 2 if binding == 0 else 1)
                    archive, digest = fixture(closed=True, object_override=obj)
                    if undefined:
                        with self.assertRaisesRegex(ValueError, "undefined symbol"):
                            verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=True)
                    else:
                        self.assertEqual(verify(archive, sha256(archive), HEAD,
                                                built_commit=BUILT, closed=True), digest)

    def test_closed_archive_rejects_nonzero_null_symbol(self):
        for offset in (0, 4, 5, 6, 8, 16, 23):
            with self.subTest(offset=offset):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                symoff, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                obj[symoff + offset] = 1
                archive, _ = fixture(closed=True, object_override=obj)
                with self.assertRaisesRegex(ValueError, "null symbol"):
                    verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=True)

    def test_closed_archive_checks_section_relative_symbol_extents(self):
        # Rebuild all hashes so semantic bounds, not checksum mismatch, decide.
        for kind in (1, 8):  # PROGBITS and NOBITS
            for symbol_type in (1, 2):  # OBJECT and FUNC
                for value, size, rejected in ((0, 4, False), (3, 1, False),
                                              (4, 0, False), (5, 0, True),
                                              (4, 1, True), (3, 2, True),
                                              (0, 2**64 - 1, True)):
                    with self.subTest(kind=kind, symbol_type=symbol_type, value=value, size=size):
                        obj = elf_fixture(with_symbols=True)
                        shoff, = struct.unpack_from("<Q", obj, 40)
                        symoff, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                        struct.pack_into("<I", obj, shoff + 64 + 4, kind)
                        obj[symoff + 24 + 4] = 0x10 | symbol_type
                        struct.pack_into("<QQ", obj, symoff + 24 + 8, value, size)
                        archive, digest = fixture(closed=True, object_override=obj)
                        if rejected:
                            with self.assertRaisesRegex(ValueError, "symbol extent"):
                                verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=True)
                        else:
                            self.assertEqual(verify(archive, sha256(archive), HEAD,
                                                    built_commit=BUILT, closed=True), digest)
        for index in (0xfff1, 0xfff2):  # ABS and COMMON are not section-relative
            with self.subTest(index=index):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                symoff, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                struct.pack_into("<HQQ", obj, symoff + 24 + 6, index, 8, 16)
                archive, digest = fixture(closed=True, object_override=obj)
                self.assertEqual(verify(archive, sha256(archive), HEAD,
                                        built_commit=BUILT, closed=True), digest)

    def test_closed_separate_section_name_table(self):
        for case in ("good", "offset", "empty", "first", "last", "name", "alignment", "size"):
            with self.subTest(case=case):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                names = b"\x00.text\x00"
                start = len(obj) + 64
                obj.extend(struct.pack("<IIQQQQIIQQ", 0, 3, 0, 0, start, len(names), 0, 0, 1, 0))
                obj.extend(names)
                struct.pack_into("<HH", obj, 60, 5, 4)
                struct.pack_into("<I", obj, shoff + 64, 1)
                if case == "offset":
                    struct.pack_into("<Q", obj, shoff + 256 + 24, len(obj) + 1)
                elif case == "empty":
                    struct.pack_into("<Q", obj, shoff + 256 + 32, 0)
                elif case == "first":
                    obj[start] = 1
                elif case == "last":
                    obj[-1] = 1
                elif case == "name":
                    struct.pack_into("<I", obj, shoff + 64, len(names))
                elif case == "alignment":
                    struct.pack_into("<Q", obj, shoff + 256 + 48, 3)
                elif case == "size":
                    struct.pack_into("<Q", obj, shoff + 256 + 32, 2**64 - 1)
                if case == "good":
                    _verify_closed_symbols(obj)
                else:
                    reason = ("section alignment" if case == "alignment" else
                              "section name outside" if case == "name" else
                              "section-name table bounds")
                    with self.assertRaisesRegex(ValueError, reason):
                        _verify_closed_symbols(obj)

    def test_closed_section_name_storage_is_disjoint(self):
        for case in ("headers", "symbols", "strings", "text", "separate", "shared", "referenced", "nobits"):
            with self.subTest(case=case):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                text_off, = struct.unpack_from("<Q", obj, shoff + 64 + 24)
                str_off, = struct.unpack_from("<Q", obj, shoff + 128 + 24)
                sym_off, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                if case == "shared":
                    struct.pack_into("<H", obj, 62, 2)
                else:
                    names_off = len(obj) + 64
                    start = {"headers": shoff, "symbols": sym_off,
                             "strings": str_off, "text": text_off,
                             "nobits": text_off}.get(case, names_off)
                    obj.extend(struct.pack("<IIQQQQIIQQ", 0, 3, 0, 0, start, 1, 0, 0, 1, 0))
                    obj.append(0)
                    struct.pack_into("<HH", obj, 60, 5, 4)
                    if case == "referenced":
                        struct.pack_into("<H", obj, sym_off + 24 + 6, 4)
                    elif case == "nobits":
                        struct.pack_into("<I", obj, shoff + 64 + 4, 8)
                if case in ("headers", "symbols", "strings", "text"):
                    with self.assertRaisesRegex(ValueError, "overlap"):
                        _verify_closed_symbols(obj)
                else:
                    _verify_closed_symbols(obj)

    def test_closed_archive_section_name_storage_is_disjoint(self):
        for case in ("headers", "symbols", "strings", "text", "separate", "shared", "referenced", "nobits"):
            with self.subTest(case=case):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                text_off, = struct.unpack_from("<Q", obj, shoff + 64 + 24)
                str_off, = struct.unpack_from("<Q", obj, shoff + 128 + 24)
                sym_off, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                if case == "shared":
                    struct.pack_into("<H", obj, 62, 2)
                else:
                    names_off = len(obj) + 64
                    start = {"headers": shoff, "symbols": sym_off,
                             "strings": str_off, "text": text_off,
                             "nobits": text_off}.get(case, names_off)
                    obj.extend(struct.pack("<IIQQQQIIQQ", 0, 3, 0, 0, start, 1, 0, 0, 1, 0))
                    obj.append(0)
                    struct.pack_into("<HH", obj, 60, 5, 4)
                    if case == "referenced":
                        struct.pack_into("<H", obj, sym_off + 24 + 6, 4)
                    elif case == "nobits":
                        struct.pack_into("<I", obj, shoff + 64 + 4, 8)
                archive, digest = fixture(closed=True, object_override=obj)
                if case in ("headers", "symbols", "strings", "text"):
                    with self.assertRaisesRegex(ValueError, "overlap"):
                        verify(archive, sha256(archive), HEAD, built_commit=BUILT, closed=True)
                else:
                    self.assertEqual(verify(archive, sha256(archive), HEAD,
                                            built_commit=BUILT, closed=True), digest)

    def test_closed_requires_zero_extended_numbering_carriers(self):
        for offset, fmt in ((32, "<Q"), (40, "<I"), (44, "<I")):
            for value in (1, 2**(struct.calcsize(fmt)*8)-1):
                with self.subTest(offset=offset, value=value):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    struct.pack_into(fmt, obj, shoff + offset, value)
                    with self.assertRaisesRegex(ValueError, "extended numbering fields"):
                        _verify_closed_symbols(obj)
        _verify_closed_symbols(elf_fixture(with_symbols=True))


    def test_closed_requires_zero_remaining_reserved_section_fields(self):
        for offset, fmt in ((0, "<I"), (8, "<Q"), (16, "<Q"),
                            (24, "<Q"), (48, "<Q"), (56, "<Q")):
            for value in (1, 2**(struct.calcsize(fmt)*8)-1):
                with self.subTest(offset=offset, value=value):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    struct.pack_into(fmt, obj, shoff + offset, value)
                    with self.assertRaisesRegex(ValueError, "reserved first section fields"):
                        _verify_closed_symbols(obj)
        _verify_closed_symbols(elf_fixture(with_symbols=True))

    def test_closed_requires_symbol_table(self):
        with self.assertRaisesRegex(ValueError, "bounded section table"):
            _verify_closed_symbols(elf_fixture())

    def test_closed_symbol_check_rejects_external_reference(self):
        obj = elf_fixture(with_symbols=True, undefined_symbol=True)
        with self.assertRaisesRegex(ValueError, "undefined symbol"):
            _verify_closed_symbols(obj)

    def test_closed_requires_bounded_symbol_strings(self):
        for case in ("offset", "size", "empty", "first", "last", "name"):
            with self.subTest(case=case):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                str_offset, str_size = struct.unpack_from("<QQ", obj, shoff + 128 + 24)
                sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                if case == "offset":
                    struct.pack_into("<Q", obj, shoff + 128 + 24, len(obj) + 1)
                elif case == "size":
                    struct.pack_into("<Q", obj, shoff + 128 + 32, len(obj))
                elif case == "empty":
                    struct.pack_into("<Q", obj, shoff + 128 + 32, 0)
                elif case == "first":
                    obj[str_offset] = 1
                elif case == "last":
                    obj[str_offset + str_size - 1] = 1
                else:
                    struct.pack_into("<I", obj, sym_offset + 24, str_size)
                with self.assertRaisesRegex(ValueError, "string table"):
                    _verify_closed_symbols(obj)

    def test_closed_requires_consistent_symbol_binding_boundary(self):
        for first_global, binding, rejected in ((0, 1, True), (3, 1, True),
                                                (2, 1, True), (1, 0, True),
                                                (1, 1, False), (1, 2, False),
                                                (2, 0, False)):
            with self.subTest(first_global=first_global, binding=binding):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                struct.pack_into("<I", obj, shoff + 192 + 44, first_global)
                obj[sym_offset + 24 + 4] = (binding << 4) | 1
                if rejected:
                    with self.assertRaisesRegex(ValueError, "symbol binding boundary"):
                        _verify_closed_symbols(obj)
                else:
                    _verify_closed_symbols(obj)

    def test_closed_requires_disjoint_table_storage(self):
        for case in ("strings-in-symbols", "strings-in-headers", "symbols-in-headers"):
            with self.subTest(case=case):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                if case == "symbols-in-headers":
                    # The last symbol byte and the first SHT_NULL byte are zero.
                    # Shift the headers left one byte so both ranges own it.
                    obj[shoff - 1:-1] = obj[shoff:]
                    struct.pack_into("<Q", obj, 40, shoff - 1)
                else:
                    start = sym_offset if case == "strings-in-symbols" else shoff
                    struct.pack_into("<QQ", obj, shoff + 128 + 24, start, 8)
                with self.assertRaisesRegex(ValueError, "overlapping closed ELF tables"):
                    _verify_closed_symbols(obj)
        # Adjacent but non-overlapping ranges remain valid.
        _verify_closed_symbols(elf_fixture(with_symbols=True))

    def test_closed_requires_null_first_section(self):
        for kind in (1, 2, 3, 8, 0xffffffff):
            with self.subTest(kind=kind):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                struct.pack_into("<I", obj, shoff + 4, kind)
                with self.assertRaisesRegex(ValueError, "null first section"):
                    _verify_closed_symbols(obj)
        _verify_closed_symbols(elf_fixture(with_symbols=True))

    def test_closed_symbol_requires_used_section(self):
        for kind, index, rejected in ((0, 1, True), (1, 1, False), (8, 1, False),
                                      (0, 0xfff1, False), (0, 0xfff2, False)):
            with self.subTest(kind=kind, index=index):
                obj = elf_fixture(with_symbols=True)
                shoff, = struct.unpack_from("<Q", obj, 40)
                sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                struct.pack_into("<I", obj, shoff + 64 + 4, kind)
                struct.pack_into("<H", obj, sym_offset + 24 + 6, index)
                if rejected:
                    with self.assertRaisesRegex(ValueError, "unused section"):
                        _verify_closed_symbols(obj)
                else:
                    _verify_closed_symbols(obj)

    def test_closed_combines_binding_boundary_and_section_bounds(self):
        for first_global, binding, rejected in ((0, 1, True), (3, 1, True),
                                                (2, 1, True), (1, 0, True),
                                                (1, 1, False), (1, 2, False),
                                                (2, 0, False)):
            for case in ("offset", "end", "header", "empty-at-eof", "nobits", "valid"):
                with self.subTest(first_global=first_global, binding=binding, case=case):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                    struct.pack_into("<I", obj, shoff + 192 + 44, first_global)
                    obj[sym_offset + 24 + 4] = (binding << 4) | 1
                    start, size = {
                        "offset": (len(obj) + 1, 1),
                        "end": (len(obj) - 1, 2),
                        "header": (63, 1),
                        "empty-at-eof": (len(obj), 0),
                        "nobits": (len(obj), len(obj) + 1),
                        "valid": (64, 4),
                    }[case]
                    struct.pack_into("<QQ", obj, shoff + 64 + 24, start, size)
                    if case == "nobits":
                        struct.pack_into("<I", obj, shoff + 64 + 4, 8)
                    if rejected:
                        with self.assertRaisesRegex(ValueError, "symbol binding boundary"):
                            _verify_closed_symbols(obj)
                    elif case in ("offset", "end", "header"):
                        with self.assertRaisesRegex(ValueError, "referenced section bounds"):
                            _verify_closed_symbols(obj)
                    else:
                        _verify_closed_symbols(obj)

    def test_closed_object_and_function_symbol_extents(self):
        for kind in (1, 8):  # PROGBITS and NOBITS
            for symbol_type in (1, 2):  # OBJECT and FUNC
                for value, size, rejected in ((0, 4, False), (3, 1, False),
                                              (4, 0, False), (5, 0, True),
                                              (4, 1, True), (3, 2, True),
                                              (0, 2**64 - 1, True)):
                    with self.subTest(kind=kind, symbol_type=symbol_type, value=value, size=size):
                        obj = elf_fixture(with_symbols=True)
                        shoff, = struct.unpack_from("<Q", obj, 40)
                        sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                        struct.pack_into("<I", obj, shoff + 64 + 4, kind)
                        obj[sym_offset + 24 + 4] = 0x10 | symbol_type
                        struct.pack_into("<QQ", obj, sym_offset + 24 + 8, value, size)
                        if rejected:
                            with self.assertRaisesRegex(ValueError, "symbol extent"):
                                _verify_closed_symbols(obj)
                        else:
                            _verify_closed_symbols(obj)
        for index in (0xfff1, 0xfff2):  # ABS and COMMON are not section-relative
            obj = elf_fixture(with_symbols=True)
            shoff, = struct.unpack_from("<Q", obj, 40)
            sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
            struct.pack_into("<HQQ", obj, sym_offset + 24 + 6, index, 8, 16)
            _verify_closed_symbols(obj)

    def test_closed_referenced_section_cannot_alias_tables(self):
        for kind in (1, 8):  # PROGBITS and NOBITS
            for case in ("strings", "symbols", "headers", "partial", "adjacent", "empty"):
                with self.subTest(kind=kind, case=case):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    str_offset, = struct.unpack_from("<Q", obj, shoff + 128 + 24)
                    sym_offset, = struct.unpack_from("<Q", obj, shoff + 192 + 24)
                    start, size = {
                        "strings": (str_offset, 4), "symbols": (sym_offset, 4),
                        "headers": (shoff, 4), "partial": (str_offset - 1, 2),
                        "adjacent": (64, 4), "empty": (sym_offset, 0),
                    }[case]
                    struct.pack_into("<I", obj, shoff + 64 + 4, kind)
                    struct.pack_into("<QQ", obj, shoff + 64 + 24, start, size)
                    if kind == 1 and case in ("strings", "symbols", "headers", "partial"):
                        with self.assertRaisesRegex(ValueError, "referenced section overlaps"):
                            _verify_closed_symbols(obj)
                    else:
                        _verify_closed_symbols(obj)

    def test_closed_section_alignment(self):
        for index, kind in ((1, 1), (1, 8), (2, 3), (3, 2)):
            for align in (0, 1, 2, 4, 3, 6, 2**64 - 1):
                with self.subTest(index=index, kind=kind, align=align):
                    obj = elf_fixture(with_symbols=True)
                    shoff, = struct.unpack_from("<Q", obj, 40)
                    section_offset = shoff + index * 64
                    struct.pack_into("<I", obj, section_offset + 4, kind)
                    struct.pack_into("<Q", obj, section_offset + 48, align)
                    if align and align & (align - 1):
                        with self.assertRaisesRegex(ValueError, "section alignment"):
                            _verify_closed_symbols(obj)
                    else:
                        _verify_closed_symbols(obj)

    def test_closed_requires_closed_core_marker(self):
        archive, _ = fixture(closed=True, core="amd64-only")
        with self.assertRaisesRegex(ValueError, "unexpected build metadata: CORE"):
            verify(archive, sha256(archive), HEAD, closed=True)


if __name__ == "__main__":
    unittest.main()
