"""CLI regression for malformed compressed profile-14 archive members."""
import hashlib
import importlib.util
import io
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib

SCRIPT = Path(__file__).resolve().parents[1] / "tools/linux/verify_profile14_artifact.py"
SOURCE = "a" * 40
RUN = "123"
ATTEMPT = "1"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture(method, map_payload=b"synthetic map"):
    image = bytes(2 * 1024 * 1024)
    members = {
        "linux-direct-elf4.bin": image,
        "linux-direct-elf4.elf": b"synthetic ELF",
        "linux-direct-elf4.map": map_payload,
        "SHA256SUMS.linux-direct.txt": f"image-bytes {len(image)}\nimage-sha256 {digest(image)}\n".encode(),
        "BUILD_INFO.txt": (f"source_commit={SOURCE}\nworkflow_run={RUN}\nrun_attempt={ATTEMPT}\n"
                           "compiler=fixture\nqualification=host-and-aarch64-diagnostics-only\n"
                           "pinned_kernel_replay=not-run-kernel-unavailable\n").encode(),
    }
    members["SHA256SUMS.artifact"] = "".join(f"{digest(data)}  {name}\n" for name, data in members.items()).encode()
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, "w", compression=method) as archive:
        for name, data in members.items():
            archive.writestr(name, data)
    return stream.getvalue(), tuple(members)


class Profile14CompressionTests(unittest.TestCase):
    def run_cli(self, data):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "artifact.zip"
            path.write_bytes(data)
            return subprocess.run([sys.executable, *(["-O"] if sys.flags.optimize else []), str(SCRIPT), str(path),
                                   "--archive-sha", digest(data), "--source", SOURCE, "--run", RUN,
                                   "--attempt", ATTEMPT], capture_output=True, text=True, timeout=30)

    def test_valid_controls(self):
        methods = [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            with self.subTest(method=method):
                result = self.run_cli(fixture(method)[0])
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", result.stdout)
                self.assertEqual(result.stderr, "")

    @unittest.skipUnless(importlib.util.find_spec("bz2") is not None
                         and importlib.util.find_spec("lzma") is not None,
                         "BZIP2 or LZMA unavailable")
    def test_valid_mixed_compression_methods(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            payloads = [archive.read(name) for name in names]
        methods = (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED,
                   zipfile.ZIP_BZIP2, zipfile.ZIP_LZMA)
        # Rotate the method assignment so each member uses every allowed
        # method once, including the three manifest and receipt members.
        for rotation in range(len(methods)):
            with self.subTest(rotation=rotation):
                stream = io.BytesIO()
                assigned = [methods[(index + rotation) % len(methods)]
                            for index in range(len(names))]
                with zipfile.ZipFile(stream, "w") as archive:
                    for name, payload, method in zip(names, payloads, assigned):
                        archive.writestr(name, payload, compress_type=method)
                raw = stream.getvalue()
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    self.assertEqual([item.compress_type for item in archive.infolist()],
                                     assigned)
                    self.assertEqual([archive.read(name) for name in names], payloads)
                result = self.run_cli(raw)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", result.stdout)
                self.assertEqual(result.stderr, "")

    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_corrupt_lzma_properties(self):
        from lzma import LZMAError

        original, names = fixture(zipfile.ZIP_LZMA)
        for name in names:
            with self.subTest(name=name):
                data = bytearray(original)
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    offset = archive.getinfo(name).header_offset
                name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
                payload = offset + 30 + name_length + extra_length
                # ZIP LZMA header is two version bytes, a two-byte property size,
                # then the LZMA1 property bytes. 0xff is not a valid property.
                self.assertGreaterEqual(struct.unpack_from("<H", data, payload + 2)[0], 1)
                data[payload + 4] = 0xff
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    with self.assertRaises(LZMAError):
                        archive.read(name)
                result = self.run_cli(data)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn("Profile 14 artifact refused:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


    @unittest.skipUnless(importlib.util.find_spec("bz2") is not None, "BZIP2 unavailable")
    def test_corrupt_bzip2_magic(self):
        original, names = fixture(zipfile.ZIP_BZIP2)
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", control.stdout)
        self.assertEqual(control.stderr, "")
        for name in names:
            with self.subTest(name=name):
                data = bytearray(original)
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    offset = archive.getinfo(name).header_offset
                name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
                payload = offset + 30 + name_length + extra_length
                self.assertEqual(data[payload:payload + 3], b"BZh")
                data[payload] = 0
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    with self.assertRaises(OSError):
                        archive.read(name)
                result = self.run_cli(data)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn("Profile 14 artifact refused:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


    def test_corrupt_deflate_reserved_block_type(self):
        import zlib

        original, names = fixture(zipfile.ZIP_DEFLATED)
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertEqual(control.stderr, "")
        for name in names:
            with self.subTest(name=name):
                data = bytearray(original)
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    offset = archive.getinfo(name).header_offset
                name_length, extra_length = struct.unpack_from("<HH", data, offset + 26)
                payload = offset + 30 + name_length + extra_length
                # BTYPE=3 is reserved in the first raw DEFLATE block header.
                self.assertNotEqual(data[payload] & 6, 6)
                data[payload] |= 6
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    with self.assertRaises(zlib.error):
                        archive.read(name)
                result = self.run_cli(data)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn("Profile 14 artifact refused:", result.stderr)
                self.assertNotIn("Traceback", result.stderr)


    def test_reject_nul_suffixed_member_names(self):
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                members = {name: archive.read(name) for name in names}
            for target in names:
                with self.subTest(method=method, target=target):
                    stream = io.BytesIO()
                    with zipfile.ZipFile(stream, "w", compression=method) as archive:
                        for name, data in members.items():
                            archive.writestr(name + "~ignored" if name == target else name, data)
                    raw = stream.getvalue()
                    marker = (target + "~ignored").encode("ascii")
                    self.assertEqual(raw.count(marker), 2)
                    damaged = raw.replace(marker, (target + "\0ignored").encode("ascii"))
                    with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                        self.assertEqual(set(archive.namelist()), set(names))
                        self.assertEqual(archive.getinfo(target).orig_filename, target + "\0ignored")
                        self.assertEqual(archive.read(target), members[target])
                    result = self.run_cli(damaged)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertIn("noncanonical ZIP member name", result.stderr)
                    self.assertNotIn("Traceback", result.stderr)


    def test_reject_conflicting_local_compression_method(self):
        for method, wrong in ((zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED),
                              (zipfile.ZIP_DEFLATED, zipfile.ZIP_STORED)):
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                members = {name: archive.read(name) for name in names}
                offsets = {name: archive.getinfo(name).header_offset for name in names}
            for name in names:
                with self.subTest(method=method, name=name):
                    damaged = bytearray(original)
                    offset = offsets[name]
                    self.assertEqual(struct.unpack_from("<H", damaged, offset + 8)[0], method)
                    struct.pack_into("<H", damaged, offset + 8, wrong)
                    with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                        self.assertEqual(archive.read(name), members[name])
                    result = self.run_cli(damaged)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertIn("ZIP compression method mismatch", result.stderr)
                    self.assertNotIn("Traceback", result.stderr)


    def test_reject_conflicting_local_flags(self):
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                members = {name: archive.read(name) for name in names}
                offsets = {name: archive.getinfo(name).header_offset for name in names}
            for name in names:
                for bit in (1 << index for index in range(16)):  # every local flag bit
                    with self.subTest(method=method, name=name, bit=bit):
                        damaged = bytearray(original)
                        offset = offsets[name] + 6
                        flags = struct.unpack_from("<H", damaged, offset)[0]
                        self.assertEqual(flags & bit, 0)
                        struct.pack_into("<H", damaged, offset, flags | bit)
                        with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                            self.assertEqual(archive.read(name), members[name])
                        result = self.run_cli(damaged)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertIn("ZIP flags mismatch", result.stderr)
                        self.assertNotIn("Traceback", result.stderr)


    def test_reject_explicit_special_member_attributes(self):
        import stat

        # Keep content, names and manifests identical; vary only central metadata.
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            original, names = fixture(method)
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                members = {name: archive.read(name) for name in names}

            def repack(target, system, attributes):
                stream = io.BytesIO()
                with zipfile.ZipFile(stream, "w") as archive:
                    for name, data in members.items():
                        info = zipfile.ZipInfo(name)
                        info.compress_type = method
                        if name == target:
                            info.create_system = system
                            info.external_attr = attributes
                        archive.writestr(info, data)
                return stream.getvalue()

            for system, attrs in ((3, 0o600 << 16), (3, (stat.S_IFREG | 0o644) << 16), (0, 0x20)):
                with self.subTest(method=method, system=system, attrs=attrs):
                    result = self.run_cli(repack(names[0], system, attrs))
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stderr, "")
            # Ordinary attributes may coexist; adding any special bit must refuse.
            for system in (0, 3):
                unix_bits = ((stat.S_IFREG | 0o644) << 16) if system == 3 else 0
                for bits in (0x01, 0x02, 0x04, 0x20, 0x27):
                    for special in (0, 0x08, 0x10, 0x18):
                        attrs = unix_bits | bits | special
                        with self.subTest(method=method, system=system, attrs=attrs):
                            data = repack(names[0], system, attrs)
                            with zipfile.ZipFile(io.BytesIO(data)) as archive:
                                self.assertEqual(archive.getinfo(names[0]).external_attr, attrs)
                                self.assertEqual(archive.read(names[0]), members[names[0]])
                            result = self.run_cli(data)
                            if special:
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("nonregular ZIP member", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)
                            else:
                                self.assertEqual(result.returncode, 0, result.stderr)
                                self.assertEqual(result.stderr, "")
            invalid = [(3, (kind | 0o600) << 16) for kind in
                       (stat.S_IFDIR, stat.S_IFLNK, stat.S_IFIFO, stat.S_IFCHR, stat.S_IFBLK, stat.S_IFSOCK)]
            invalid.extend(((0, 0x10), (3, (stat.S_IFREG | 0o644) << 16 | 0x10),
                            (0, 0x08), (3, (stat.S_IFREG | 0o644) << 16 | 0x08)))
            for target in names:
                for system, attrs in invalid:
                    with self.subTest(method=method, target=target, system=system, attrs=attrs):
                        damaged = repack(target, system, attrs)
                        with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                            self.assertEqual(archive.getinfo(target).external_attr, attrs)
                            self.assertEqual(archive.read(target), members[target])
                        result = self.run_cli(damaged)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertIn("nonregular ZIP member", result.stderr)
                        self.assertNotIn("Traceback", result.stderr)


    def test_reject_members_on_nonzero_disks(self):
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                members = {name: archive.read(name) for name in names}
                offset = archive.start_dir
            # Walk the central directory rather than searching compressed bytes.
            for name in names:
                self.assertEqual(original[offset:offset + 4], b"PK\x01\x02")
                name_len, extra_len, comment_len = struct.unpack_from("<HHH", original, offset + 28)
                self.assertEqual(original[offset + 46:offset + 46 + name_len], name.encode("ascii"))
                self.assertEqual(struct.unpack_from("<H", original, offset + 34)[0], 0)
                for disk in (1, 2, 0x8000, 0xfffe, 0xffff):
                    with self.subTest(method=method, name=name, disk=disk):
                        damaged = bytearray(original)
                        struct.pack_into("<H", damaged, offset + 34, disk)
                        with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                            self.assertEqual(archive.getinfo(name).volume, disk)
                            self.assertEqual(archive.read(name), members[name])
                        result = self.run_cli(damaged)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertIn("ZIP member starts on a nonzero disk", result.stderr)
                        self.assertNotIn("Traceback", result.stderr)
                offset += 46 + name_len + extra_len + comment_len

    def test_receipt_contract_even_when_all_digests_match(self):
        # Integrate the provenance matrix from qa/profile14-provenance-contract-dec13-slot5
        # into the existing CI-targeted compression suite, preserving its optimized CLI mode.
        original, names = fixture(zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            members = {name: archive.read(name) for name in names}
        good = members["BUILD_INFO.txt"]
        cases = [
            (good, None),
            (good.replace(b"not-run-kernel-unavailable", b"passed"), None),
            (good.replace(SOURCE.encode(), b"b" * 40), "receipt provenance mismatch"),
            (good.replace(b"workflow_run=" + RUN.encode(), b"workflow_run=124"), "receipt provenance mismatch"),
            (good.replace(b"run_attempt=" + ATTEMPT.encode(), b"run_attempt=2"), "receipt provenance mismatch"),
            (good + b"run_attempt=1\n", "receipt provenance mismatch"),
            (good[:-1], "receipt provenance mismatch"),
            (good.replace(b"compiler=fixture", b"compiler="), "invalid compiler or qualification"),
            (good.replace(b"host-and-aarch64-diagnostics-only", b"hardware-qualified"), "invalid compiler or qualification"),
            (good.replace(b"not-run-kernel-unavailable", b"skipped"), "invalid replay outcome"),
            (good.replace(b"not-run-kernel-unavailable", b""), "invalid replay outcome"),
            (good.replace(b"compiler=fixture", b"compiler=\xff"), "codec can't decode"),
            (good.replace(b"compiler=fixture", b"compiler=" + b"x" * 4096), "oversized receipt or manifest"),
        ]
        for info, diagnostic in cases:
            with self.subTest(receipt=info[:150]):
                payloads = {**members, "BUILD_INFO.txt": info}
                payloads["SHA256SUMS.artifact"] = "".join(
                    f"{digest(payloads[name])}  {name}\n" for name in names
                    if name != "SHA256SUMS.artifact").encode("ascii")
                stream = io.BytesIO()
                with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_DEFLATED) as archive:
                    for name, data in payloads.items():
                        archive.writestr(name, data)
                result = self.run_cli(stream.getvalue())
                if diagnostic is None:
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stderr, "")
                    self.assertIn(info.decode().splitlines()[-1], result.stdout)
                else:
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertIn("Profile 14 artifact refused:", result.stderr)
                    self.assertIn(diagnostic, result.stderr)
                    self.assertNotIn("Traceback", result.stderr)


    def test_reject_nonzero_end_record_disk_fields(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for use_zip64 in (False, True):
                # Lower the writer threshold to exercise real ZIP64 end records
                # without allocating gigabytes. The CLI runs unmodified.
                with patch.object(zipfile, "ZIP64_LIMIT", 1 if use_zip64 else zipfile.ZIP64_LIMIT):
                    raw, names = fixture(method)
                for comment in (b"", b"synthetic archive comment"):
                    with self.subTest(method=method, zip64=use_zip64, comment=comment):
                        original = raw[:-2] + struct.pack("<H", len(comment)) + comment
                        end = len(original) - len(comment) - 22
                        self.assertEqual(original[end:end + 4], b"PK\x05\x06")
                        control = self.run_cli(original)
                        self.assertEqual(control.returncode, 0, control.stderr)
                        self.assertEqual(control.stderr, "")
                        with zipfile.ZipFile(io.BytesIO(original)) as archive:
                            members = {name: archive.read(name) for name in names}
                        fields = [(end + off, "<H", value)
                                  for off in (4, 6) for value in (1, 0x8000, 0xffff)]
                        if use_zip64:
                            locator, record = end - 20, end - 76
                            self.assertEqual(original[locator:locator + 4], b"PK\x06\x07")
                            self.assertEqual(original[record:record + 4], b"PK\x06\x06")
                            fields += [(record + off, "<I", value)
                                       for off in (16, 20) for value in (1, 0x80000000, 0xffffffff)]
                            fields.append((locator + 16, "<I", 0))
                        for offset, fmt, wrong in fields:
                            with self.subTest(offset=offset, wrong=wrong):
                                damaged = bytearray(original)
                                self.assertNotEqual(struct.unpack_from(fmt, damaged, offset)[0], wrong)
                                struct.pack_into(fmt, damaged, offset, wrong)
                                # CPython reads identical payloads despite the split-disk claim.
                                with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                                    self.assertEqual({name: archive.read(name) for name in names}, members)
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP end record disk mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)



    def test_reject_inconsistent_end_record_member_counts(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for use_zip64 in (False, True):
                with patch.object(zipfile, "ZIP64_LIMIT", 1 if use_zip64 else zipfile.ZIP64_LIMIT):
                    raw, names = fixture(method)
                for comment in (b"", b"comment"):
                    original = raw[:-2] + struct.pack("<H", len(comment)) + comment
                    end = len(original) - len(comment) - 22
                    self.assertEqual(original[end:end + 4], b"PK\x05\x06")
                    control = self.run_cli(original)
                    self.assertEqual(control.returncode, 0, control.stderr)
                    self.assertEqual(control.stderr, "")
                    with zipfile.ZipFile(io.BytesIO(original)) as archive:
                        members = {name: archive.read(name) for name in names}
                    fields = [(end + 8, "<H"), (end + 10, "<H")]
                    if use_zip64:
                        record = end - 76
                        self.assertEqual(original[record:record + 4], b"PK\x06\x06")
                        fields += [(record + 24, "<Q"), (record + 32, "<Q")]
                        for counts in ((0xffff, len(names)), (len(names), 0xffff), (0xffff, 0xffff)):
                            with self.subTest(method=method, comment=comment, legacy_counts=counts):
                                sentinel = bytearray(original)
                                struct.pack_into("<HH", sentinel, end + 8, *counts)
                                control = self.run_cli(sentinel)
                                self.assertEqual(control.returncode, 0, control.stderr)
                                self.assertEqual(control.stderr, "")
                                with zipfile.ZipFile(io.BytesIO(sentinel)) as archive:
                                    self.assertEqual({name: archive.read(name) for name in names}, members)
                    for offset, fmt in fields:
                        if fmt == "<H":
                            wrong_values = (0, len(names) + 1, 0x8000, 0xfffe)
                            if not use_zip64:
                                wrong_values += (0xffff,)
                        else:
                            wrong_values = (0, len(names) + 1, 0x8000000000000000, 0xffffffffffffffff)
                        for wrong in wrong_values:
                            with self.subTest(method=method, zip64=use_zip64, comment=comment,
                                              offset=offset, wrong=wrong):
                                damaged = bytearray(original)
                                self.assertNotEqual(struct.unpack_from(fmt, damaged, offset)[0], wrong)
                                struct.pack_into(fmt, damaged, offset, wrong)
                                with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                                    self.assertEqual({name: archive.read(name) for name in names}, members)
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP end record member count mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)


    def test_reject_agreeing_but_wrong_end_record_member_counts(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for use_zip64 in (False, True):
                with patch.object(zipfile, "ZIP64_LIMIT", 1 if use_zip64 else zipfile.ZIP64_LIMIT):
                    raw, names = fixture(method)
                for comment in (b"", b"comment"):
                    original = raw[:-2] + struct.pack("<H", len(comment)) + comment
                    end = len(original) - len(comment) - 22
                    self.assertEqual(original[end:end + 4], b"PK\x05\x06")
                    control = self.run_cli(original)
                    self.assertEqual(control.returncode, 0, control.stderr)
                    self.assertEqual(control.stderr, "")
                    with zipfile.ZipFile(io.BytesIO(original)) as archive:
                        members = {name: archive.read(name) for name in names}
                    if use_zip64:
                        record = end - 76
                        self.assertEqual(original[record:record + 4], b"PK\x06\x06")
                    for wrong in (0, len(names) - 1, len(names) + 1):
                        for legacy in ((wrong, 0xffff) if use_zip64 else (wrong,)):
                            with self.subTest(method=method, zip64=use_zip64, comment=comment,
                                              wrong=wrong, legacy=legacy):
                                damaged = bytearray(original)
                                struct.pack_into("<HH", damaged, end + 8, legacy, legacy)
                                if use_zip64:
                                    struct.pack_into("<QQ", damaged, record + 24, wrong, wrong)
                                with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                                    self.assertEqual({name: archive.read(name) for name in names}, members)
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP end record member count mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)


    def assert_zip64_end_mutation_refused(self, original, damaged, offset, members, diagnostic):
        # Patched CPython versions may reject corrupt ZIP64 framing before our
        # validator sees it. Still require a clean CLI refusal on every version.
        self.assertEqual(damaged[:offset], original[:offset])
        self.assertEqual(damaged[offset + 8:], original[offset + 8:])
        self.assertNotEqual(damaged[offset:offset + 8], original[offset:offset + 8])
        try:
            with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                self.assertEqual({name: archive.read(name) for name in members}, members)
        except zipfile.BadZipFile as error:
            self.assertIn(str(error), (
                "Corrupt zip64 end of central directory record",
                "Corrupt zip64 end of central directory locator",
            ))
            diagnostic = str(error)
        result = self.run_cli(damaged)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertEqual(result.stderr.strip(), "Profile 14 artifact refused: " + diagnostic)

    def test_reject_inconsistent_zip64_locator_offset(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            with patch.object(zipfile, "ZIP64_LIMIT", 1):
                raw, names = fixture(method)
            for comment in (b"", b"comment"):
                for prefix in (b"", b"prefix"):
                    original = prefix + raw[:-2] + struct.pack("<H", len(comment)) + comment
                    end = len(original) - len(comment) - 22
                    locator = end - 20
                    record = locator - 56
                    self.assertEqual(original[locator:locator + 4], b"PK\x06\x07")
                    self.assertEqual(original[record:record + 4], b"PK\x06\x06")
                    expected = record - len(prefix)
                    self.assertEqual(struct.unpack_from("<Q", original, locator + 8)[0], expected)
                    control = self.run_cli(original)
                    self.assertEqual(control.returncode, 0, control.stderr)
                    self.assertEqual(control.stderr, "")
                    with zipfile.ZipFile(io.BytesIO(original)) as archive:
                        members = {name: archive.read(name) for name in names}
                    for wrong in (0, expected - 1, expected + 1, (1 << 64) - 1):
                        with self.subTest(method=method, comment=comment, prefix=prefix, wrong=wrong):
                            damaged = bytearray(original)
                            struct.pack_into("<Q", damaged, locator + 8, wrong)
                            self.assert_zip64_end_mutation_refused(
                                original, damaged, locator + 8, members, "ZIP64 locator offset mismatch")

    def test_zip64_locator_at_maximum_comment_boundary(self):
        from unittest.mock import patch

        comment = b"x" * 65535
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            with patch.object(zipfile, "ZIP64_LIMIT", 1):
                raw, names = fixture(method)
            for prefix in (b"", b"prefix"):
                with self.subTest(method=method, prefix=prefix):
                    original = prefix + raw[:-2] + struct.pack("<H", len(comment)) + comment
                    locator = len(original) - len(comment) - 22 - 20
                    self.assertEqual(original[locator:locator + 4], b"PK\x06\x07")
                    expected = struct.unpack_from("<Q", original, locator + 8)[0]
                    control = self.run_cli(original)
                    self.assertEqual(control.returncode, 0, control.stderr)
                    self.assertEqual(control.stderr, "")
                    self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", control.stdout)
                    damaged = bytearray(original)
                    struct.pack_into("<Q", damaged, locator + 8, expected + 1)
                    with zipfile.ZipFile(io.BytesIO(original)) as valid:
                        members = {name: valid.read(name) for name in names}
                    self.assert_zip64_end_mutation_refused(
                        original, damaged, locator + 8, members, "ZIP64 locator offset mismatch")



    def test_reject_local_crc_mismatch_without_descriptor(self):
        class NonSeekable(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation("seek")

        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for stream_type in (io.BytesIO, NonSeekable):
                for force_zip64 in (False, True):
                    stream = stream_type()
                    with zipfile.ZipFile(stream, "w", compression=method) as bundle:
                        for name, data in files.items():
                            with bundle.open(name, "w", force_zip64=force_zip64) as out:
                                out.write(data)
                    raw = stream.getvalue()
                    control = self.run_cli(raw)
                    self.assertEqual(control.returncode, 0, control.stderr)
                    self.assertEqual(control.stderr, "")
                    if stream_type is NonSeekable:
                        continue
                    with zipfile.ZipFile(io.BytesIO(raw)) as bundle:
                        for item in bundle.infolist():
                            for mask in (1, 0x80000000, 0xffffffff):
                                with self.subTest(method=method, force_zip64=force_zip64,
                                                  name=item.filename, mask=mask):
                                    self.assertFalse(item.flag_bits & 8)
                                    damaged = bytearray(raw)
                                    struct.pack_into("<I", damaged, item.header_offset + 14,
                                                     item.CRC ^ mask)
                                    with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                        self.assertEqual(read.read(item.filename), files[item.filename])
                                    result = self.run_cli(damaged)
                                    self.assertEqual(result.returncode, 2, result.stderr)
                                    self.assertEqual(result.stdout, "")
                                    self.assertIn("ZIP local CRC mismatch", result.stderr)
                                    self.assertNotIn("Traceback", result.stderr)


    def test_reject_local_size_mismatch_without_descriptor(self):
        class NonSeekable(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation("seek")

        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for stream_type in (io.BytesIO, NonSeekable):
                for force_zip64 in (False, True):
                    stream = stream_type()
                    with zipfile.ZipFile(stream, "w", compression=method) as bundle:
                        for name, data in files.items():
                            with bundle.open(name, "w", force_zip64=force_zip64) as out:
                                out.write(data)
                    raw = stream.getvalue()
                    control = self.run_cli(raw)
                    self.assertEqual(control.returncode, 0, control.stderr)
                    self.assertEqual(control.stderr, "")
                    if stream_type is NonSeekable:
                        continue
                    with zipfile.ZipFile(io.BytesIO(raw)) as bundle:
                        for item in bundle.infolist():
                            self.assertFalse(item.flag_bits & 8)
                            if force_zip64:
                                name_length = struct.unpack_from("<H", raw, item.header_offset + 26)[0]
                                extra = item.header_offset + 30 + name_length
                                self.assertEqual(struct.unpack_from("<HH", raw, extra), (1, 16))
                                fields = ((extra + 4, item.file_size), (extra + 12, item.compress_size))
                            else:
                                fields = ((item.header_offset + 18, item.compress_size),
                                          (item.header_offset + 22, item.file_size))
                            for offset, size in fields:
                                with self.subTest(method=method, force_zip64=force_zip64,
                                                  member=item.filename, offset=offset):
                                    damaged = bytearray(raw)
                                    struct.pack_into("<Q" if force_zip64 else "<I", damaged, offset, size ^ 1)
                                    with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                        self.assertEqual(read.read(item.filename), files[item.filename])
                                    result = self.run_cli(damaged)
                                    self.assertEqual(result.returncode, 2, result.stderr)
                                    self.assertEqual(result.stdout, "")
                                    self.assertIn("ZIP local size mismatch", result.stderr)
                                    self.assertNotIn("Traceback", result.stderr)


    def test_reject_malformed_local_zip64_extra_fields(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            out = io.BytesIO()
            with zipfile.ZipFile(out, "w", compression=method) as archive:
                for name, data in files.items():
                    info = zipfile.ZipInfo(name)
                    info.compress_type = method
                    info.extra = struct.pack("<HH", 0xcafe, 16) + bytes(16)
                    with archive.open(info, "w", force_zip64=True) as member:
                        member.write(data)
            raw = out.getvalue()
            control = self.run_cli(raw)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                for item in archive.infolist():
                    start = item.header_offset + 30 + struct.unpack_from("<H", raw, item.header_offset + 26)[0]
                    self.assertEqual(struct.unpack_from("<HH", raw, start), (0xcafe, 16))
                    self.assertEqual(struct.unpack_from("<HH", raw, start + 20), (1, 16))
                    for offset, value, message in (
                        (start, 1, "invalid local ZIP64 sizes"),
                        (start + 20, 2, "ZIP local size mismatch"),
                        (start + 22, 15, "invalid local ZIP64 sizes"),
                        (start + 22, 17, "invalid local ZIP extra field"),
                    ):
                        with self.subTest(method=method, member=item.filename, offset=offset, value=value):
                            damaged = bytearray(raw)
                            struct.pack_into("<H", damaged, offset, value)
                            with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                self.assertEqual(read.read(item.filename), files[item.filename])
                            result = self.run_cli(damaged)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertIn(message, result.stderr)
                            self.assertNotIn("Traceback", result.stderr)



    def test_mixed_local_zip64_size_fields(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            out = io.BytesIO()
            with zipfile.ZipFile(out, "w", compression=method) as archive:
                for name, data in files.items():
                    with archive.open(name, "w", force_zip64=True) as member:
                        member.write(data)
            raw = out.getvalue()
            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                for item in archive.infolist():
                    start = item.header_offset
                    extra = start + 30 + struct.unpack_from("<H", raw, start + 26)[0]
                    self.assertEqual(struct.unpack_from("<II", raw, start + 18), (0xffffffff, 0xffffffff))
                    self.assertEqual(struct.unpack_from("<HH", raw, extra), (1, 16))
                    for field, size, extended in ((start + 18, item.compress_size, extra + 12),
                                                  (start + 22, item.file_size, extra + 4)):
                        with self.subTest(method=method, member=item.filename, field=field):
                            mixed = bytearray(raw)
                            struct.pack_into("<I", mixed, field, size)
                            control = self.run_cli(mixed)
                            self.assertEqual(control.returncode, 0, control.stderr)
                            self.assertEqual(control.stderr, "")
                            for offset, fmt in ((field, "<I"), (extended, "<Q")):
                                damaged = bytearray(mixed)
                                struct.pack_into(fmt, damaged, offset, size ^ 1)
                                with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                    self.assertEqual(read.read(item.filename), files[item.filename])
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP local size mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)



    def test_reject_inconsistent_zip64_end_record_size(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            with patch.object(zipfile, "ZIP64_LIMIT", 1):
                raw, names = fixture(method)
            for comment in (b"", b"comment"):
                original = raw[:-2] + struct.pack("<H", len(comment)) + comment
                record = len(original) - len(comment) - 22 - 20 - 56
                self.assertEqual(original[record:record + 4], b"PK\x06\x06")
                self.assertEqual(struct.unpack_from("<Q", original, record + 4)[0], 44)
                control = self.run_cli(original)
                self.assertEqual(control.returncode, 0, control.stderr)
                self.assertEqual(control.stderr, "")
                with zipfile.ZipFile(io.BytesIO(original)) as archive:
                    members = {name: archive.read(name) for name in names}
                for wrong in (0, 43, 45, (1 << 64) - 1):
                    with self.subTest(method=method, comment=comment, size=wrong):
                        damaged = bytearray(original)
                        struct.pack_into("<Q", damaged, record + 4, wrong)
                        self.assert_zip64_end_mutation_refused(
                            original, damaged, record + 4, members, "ZIP64 end record size mismatch")



    def test_streaming_data_descriptor_integrity(self):
        class NonSeekable(io.BytesIO):
            def seekable(self):
                return False

            def seek(self, *args):
                raise io.UnsupportedOperation("seek")

        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for force_zip64 in (False, True):
                stream = NonSeekable()
                with zipfile.ZipFile(stream, "w", compression=method) as archive:
                    for name, data in files.items():
                        with archive.open(name, "w", force_zip64=force_zip64) as member:
                            member.write(data)
                raw = stream.getvalue()
                result = self.run_cli(raw)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stderr, "")
                unsigned = bytearray(raw)
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    for item in archive.infolist():
                        self.assertTrue(item.flag_bits & 8)
                        nl, el = struct.unpack_from("<HH", raw, item.header_offset + 26)
                        start = item.header_offset + 30 + nl + el + item.compress_size
                        self.assertEqual(raw[start:start + 4], b"PK\x07\x08")
                        width = 8 if force_zip64 else 4
                        length = 4 + 2 * width
                        # Unsigned descriptor with padding left in place to retain
                        # the original offsets. Both layouts preserve payload bytes.
                        unsigned[start:start + length] = raw[start + 4:start + 4 + length]
                        unsigned[start + length:start + length + 4] = bytes(4)
                        for offset, mask in ((start + 4, 1), (start + 8, 1), (start + 8 + width, 1),
                                             (start + 7, 0x80), (start + 7 + width, 0x80),
                                             (start + 7 + 2 * width, 0x80)):
                            with self.subTest(method=method, zip64=force_zip64,
                                              name=item.filename, offset=offset, mask=mask):
                                damaged = bytearray(raw)
                                damaged[offset] ^= mask
                                with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                    self.assertEqual(read.read(item.filename), files[item.filename])
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP data descriptor mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)
                with zipfile.ZipFile(io.BytesIO(unsigned)) as archive:
                    self.assertEqual({name: archive.read(name) for name in names}, files)
                result = self.run_cli(unsigned)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stderr, "")
                with zipfile.ZipFile(io.BytesIO(unsigned)) as archive:
                    for item in archive.infolist():
                        nl, el = struct.unpack_from("<HH", unsigned, item.header_offset + 26)
                        start = item.header_offset + 30 + nl + el + item.compress_size
                        width = 8 if force_zip64 else 4
                        for offset, mask in ((start, 1), (start + 4, 1), (start + 4 + width, 1),
                                             (start + 3, 0x80), (start + 3 + width, 0x80),
                                             (start + 3 + 2 * width, 0x80)):
                            with self.subTest(method=method, zip64=force_zip64,
                                              name=item.filename, unsigned_offset=offset, mask=mask):
                                damaged = bytearray(unsigned)
                                damaged[offset] ^= mask
                                with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                    self.assertEqual(read.read(item.filename), files[item.filename])
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP data descriptor mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)


    def test_reject_inconsistent_end_record_comment_length(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for limit in (1, zipfile.ZIP64_LIMIT):
                with patch.object(zipfile, "ZIP64_LIMIT", limit):
                    raw, names = fixture(method)
                for prefix in (b"", b"prefix"):
                    for comment in (b"", b"comment", b"x" * 65535):
                        with self.subTest(method=method, limit=limit, prefix=prefix,
                                          comment_length=len(comment)):
                            original = prefix + raw[:-2] + struct.pack("<H", len(comment)) + comment
                            end = len(original) - len(comment) - 22
                            self.assertEqual(original[end:end + 4], b"PK\x05\x06")
                            control = self.run_cli(original)
                            self.assertEqual(control.returncode, 0, control.stderr)
                            self.assertEqual(control.stderr, "")
                            damaged = bytearray(original)
                            wrong = 1 if not comment else len(comment) - 1
                            struct.pack_into("<H", damaged, end + 20, wrong)
                            with zipfile.ZipFile(io.BytesIO(original)) as valid, zipfile.ZipFile(io.BytesIO(damaged)) as invalid:
                                self.assertEqual({name: valid.read(name) for name in names},
                                                 {name: invalid.read(name) for name in names})
                            result = self.run_cli(damaged)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertIn("ZIP end record comment length mismatch", result.stderr)
                            self.assertNotIn("Traceback", result.stderr)



    def test_reject_conflicting_legacy_zip64_directory_fields(self):
        from unittest.mock import patch

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            with patch.object(zipfile, "ZIP64_LIMIT", 1):
                raw, names = fixture(method)
            for prefix in (b"", b"prefix"):
                for comment in (b"", b"comment", b"x" * 65535):
                    original = prefix + raw[:-2] + struct.pack("<H", len(comment)) + comment
                    end = len(original) - len(comment) - 22
                    record = end - 76
                    self.assertEqual(original[record:record + 4], b"PK\x06\x06")
                    size, offset = struct.unpack_from("<QQ", original, record + 40)
                    with zipfile.ZipFile(io.BytesIO(original)) as archive:
                        members = {name: archive.read(name) for name in names}
                    for legacy in ((size, offset), (0xffffffff, offset),
                                   (size, 0xffffffff), (0xffffffff, 0xffffffff)):
                        with self.subTest(method=method, prefix=prefix,
                                          comment_length=len(comment), legacy=legacy):
                            valid = bytearray(original)
                            struct.pack_into("<II", valid, end + 12, *legacy)
                            control = self.run_cli(valid)
                            self.assertEqual(control.returncode, 0, control.stderr)
                            self.assertEqual(control.stderr, "")
                            for index, correct in enumerate((size, offset)):
                                damaged = bytearray(valid)
                                struct.pack_into("<I", damaged, end + 12 + 4 * index, correct ^ 1)
                                with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                                    self.assertEqual({name: archive.read(name) for name in names},
                                                     members)
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertIn("ZIP64 central directory fields mismatch", result.stderr)
                                self.assertNotIn("Traceback", result.stderr)


    def test_external_pins_precede_archive_access_and_zip_parsing(self):
        data = b"not a ZIP archive\n"
        expected = [digest(data), SOURCE, RUN, ATTEMPT]
        cases = []
        for index, values, diagnostic in (
            (0, ("A" * 64, "a" * 63, "g" * 64, "a" * 64 + "\n"), "invalid expected archive SHA-256"),
            (1, ("A" * 40, "a" * 39, "g" * 40, "a" * 40 + "\n"), "invalid expected checkout SHA"),
            (2, ("0", "01", "+1", "1\n", "\u0661"), "invalid expected run or attempt"),
            (3, ("0", "01", "+1", "1\n", "\u0661"), "invalid expected run or attempt"),
        ):
            for value in values:
                pins = expected.copy()
                pins[index] = value
                cases.append((pins, diagnostic))
        with tempfile.TemporaryDirectory() as directory:
            present = Path(directory) / "artifact.zip"
            absent = Path(directory) / "missing.zip"
            present.write_bytes(data)

            def refuse(path, pins, diagnostic):
                result = subprocess.run(
                    [sys.executable, *(["-O"] if sys.flags.optimize else []), str(SCRIPT), str(path),
                     "--archive-sha", pins[0], "--source", pins[1], "--run", pins[2], "--attempt", pins[3]],
                    capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertEqual(result.stderr.strip(), "Profile 14 artifact refused: " + diagnostic)
                self.assertFalse(absent.exists())
                self.assertEqual(present.read_bytes(), data)

            for pins, diagnostic in cases:
                for path in (present, absent):
                    with self.subTest(pins=pins, path=path.name):
                        refuse(path, pins, diagnostic)
            # Correctly shaped but wrong digest must stop before ZIP parsing.
            wrong = expected.copy()
            wrong[0] = "0" * 64
            refuse(present, wrong, "archive SHA-256 mismatch")
            # Matching digest reaches the actual ZIP parser and fails there.
            refuse(present, expected, "File is not a zip file")


    def test_reject_malformed_local_extra_framing_without_zip64(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}

        class Unseekable(io.BytesIO):
            def seek(self, *args):
                raise OSError("unseekable")

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for streaming in (False, True):
                out = Unseekable() if streaming else io.BytesIO()
                with zipfile.ZipFile(out, "w", compression=method) as archive:
                    for name, data in files.items():
                        info = zipfile.ZipInfo(name)
                        info.compress_type = method
                        info.extra = struct.pack("<HH", 0xcafe, 8) + b"\xff" * 8
                        archive.writestr(info, data)
                raw = out.getvalue()
                control = self.run_cli(raw)
                self.assertEqual(control.returncode, 0, control.stderr)
                self.assertEqual(control.stderr, "")
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    for item in archive.infolist():
                        self.assertEqual(bool(item.flag_bits & 8), streaming)
                        start = item.header_offset + 30 + struct.unpack_from("<H", raw, item.header_offset + 26)[0]
                        self.assertEqual(struct.unpack_from("<HH", raw, start), (0xcafe, 8))
                        for length in (7, 9):
                            with self.subTest(method=method, streaming=streaming, name=item.filename, length=length):
                                damaged = bytearray(raw)
                                struct.pack_into("<H", damaged, start + 2, length)
                                with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                    self.assertEqual(read.read(item.filename), files[item.filename])
                                result = self.run_cli(damaged)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertEqual(result.stderr.strip(),
                                                 "Profile 14 artifact refused: invalid local ZIP extra field")


    def test_reject_trailing_central_extra_field_bytes(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            out = io.BytesIO()
            with zipfile.ZipFile(out, "w") as archive:
                for name, data in files.items():
                    info = zipfile.ZipInfo(name)
                    info.compress_type = method
                    info.extra = struct.pack("<HH", 0xcafe, 8) + b"\xff" * 8
                    archive.writestr(info, data)
            raw = out.getvalue()
            control = self.run_cli(raw)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                position = archive.start_dir
                for item in archive.infolist():
                    self.assertEqual(raw[position:position + 4], b"PK\x01\x02")
                    nlen, elen, clen = struct.unpack_from("<HHH", raw, position + 28)
                    start = position + 46 + nlen
                    self.assertEqual(struct.unpack_from("<HH", raw, start), (0xcafe, 8))
                    for length in (5, 6, 7):
                        with self.subTest(method=method, name=item.filename, length=length):
                            damaged = bytearray(raw)
                            struct.pack_into("<H", damaged, start + 2, length)
                            with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                self.assertEqual(read.read(item.filename), files[item.filename])
                            result = self.run_cli(damaged)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertEqual(result.stderr.strip(),
                                             "Profile 14 artifact refused: invalid central ZIP extra field")
                    position += 46 + nlen + elen + clen




    def test_reject_duplicate_central_zip64_extra_fields(self):
        from unittest.mock import patch

        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            out = io.BytesIO()
            with patch.object(zipfile, "ZIP64_LIMIT", 1):
                with zipfile.ZipFile(out, "w") as archive:
                    for name, data in files.items():
                        info = zipfile.ZipInfo(name)
                        info.compress_type = method
                        info.extra = struct.pack("<HHQQ", 0xcafe, 16, 123, 456)
                        archive.writestr(info, data)
            for prefix in (b"", b"prefix"):
                raw = prefix + out.getvalue()
                control = self.run_cli(raw)
                self.assertEqual(control.returncode, 0, control.stderr)
                self.assertEqual(control.stderr, "")
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    position = archive.start_dir
                    for item in archive.infolist():
                        self.assertEqual(raw[position:position + 4], b"PK\x01\x02")
                        nlen, elen, clen = struct.unpack_from("<HHH", raw, position + 28)
                        start = position + 46 + nlen
                        kind, length = struct.unpack_from("<HH", raw, start)
                        self.assertEqual(kind, 1)
                        second = start + 4 + length
                        self.assertEqual(struct.unpack_from("<HH", raw, second), (0xcafe, 16))
                        with self.subTest(method=method, prefix=prefix, name=item.filename):
                            damaged = bytearray(raw)
                            struct.pack_into("<H", damaged, second, 1)
                            with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                self.assertEqual(read.read(item.filename), files[item.filename])
                            result = self.run_cli(damaged)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertEqual(result.stderr.strip(),
                                             "Profile 14 artifact refused: duplicate central ZIP64 extra field")
                        position += 46 + nlen + elen + clen


    def test_central_extra_framing_after_zero_length_field(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            out = io.BytesIO()
            with zipfile.ZipFile(out, "w") as archive:
                for name, data in files.items():
                    info = zipfile.ZipInfo(name)
                    info.compress_type = method
                    info.extra = struct.pack("<HHHH", 0xcafe, 0, 0xbeef, 8) + b"\xff" * 8
                    archive.writestr(info, data)
            raw = out.getvalue()
            control = self.run_cli(raw)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                position = archive.start_dir
                for item in archive.infolist():
                    self.assertEqual(raw[position:position + 4], b"PK\x01\x02")
                    nlen, elen, clen = struct.unpack_from("<HHH", raw, position + 28)
                    start = position + 46 + nlen
                    self.assertEqual(struct.unpack_from("<HHHH", raw, start), (0xcafe, 0, 0xbeef, 8))
                    for length in (5, 6, 7):
                        with self.subTest(method=method, name=item.filename, length=length):
                            damaged = bytearray(raw)
                            struct.pack_into("<H", damaged, start + 6, length)
                            with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                self.assertEqual(read.read(item.filename), files[item.filename])
                            result = self.run_cli(damaged)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertEqual(result.stderr.strip(),
                                             "Profile 14 artifact refused: invalid central ZIP extra field")
                    position += 46 + nlen + elen + clen


    def test_reject_duplicate_local_zip64_without_size_sentinels(self):
        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}

        class Unseekable(io.BytesIO):
            def seek(self, *args):
                raise OSError("unseekable")

        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for streaming in (False, True):
                out = Unseekable() if streaming else io.BytesIO()
                with zipfile.ZipFile(out, "w") as archive:
                    for name, data in files.items():
                        info = zipfile.ZipInfo(name)
                        info.compress_type = method
                        info.extra = struct.pack("<HHQQHHQQ", 0xcafe, 16, 123, 456,
                                                 0xbeef, 16, 789, 1011)
                        archive.writestr(info, data)
                raw = out.getvalue()
                control = self.run_cli(raw)
                self.assertEqual(control.returncode, 0, control.stderr)
                self.assertEqual(control.stderr, "")
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    for item in archive.infolist():
                        self.assertEqual(bool(item.flag_bits & 8), streaming)
                        start = item.header_offset + 30 + struct.unpack_from(
                            "<H", raw, item.header_offset + 26)[0]
                        self.assertEqual(struct.unpack_from("<HH", raw, start), (0xcafe, 16))
                        self.assertEqual(struct.unpack_from("<HH", raw, start + 20), (0xbeef, 16))
                        with self.subTest(method=method, streaming=streaming, name=item.filename):
                            damaged = bytearray(raw)
                            struct.pack_into("<H", damaged, start, 1)
                            struct.pack_into("<H", damaged, start + 20, 1)
                            with zipfile.ZipFile(io.BytesIO(damaged)) as read:
                                self.assertEqual(read.read(item.filename), files[item.filename])
                            result = self.run_cli(damaged)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertEqual(result.stderr.strip(),
                                             "Profile 14 artifact refused: invalid local ZIP64 sizes")


    def test_reject_consistent_but_unequal_stored_sizes(self):
        import zlib

        class Unseekable(io.BytesIO):
            def seek(self, *args):
                raise OSError("unseekable")

        original, names = fixture(zipfile.ZIP_STORED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            files = {name: archive.read(name) for name in names}
        for streaming in (False, True):
            for force_zip64 in (False, True):
                for target in (None, *names):
                    with self.subTest(streaming=streaming, zip64=force_zip64, target=target):
                        out = Unseekable() if streaming else io.BytesIO()
                        with zipfile.ZipFile(out, "w") as archive:
                            for name, data in files.items():
                                with archive.open(name, "w", force_zip64=force_zip64) as member:
                                    member.write(data + (b"padding" if name == target else b""))
                        raw = bytearray(out.getvalue())
                        if target is None:
                            result = self.run_cli(raw)
                            self.assertEqual(result.returncode, 0, result.stderr)
                            self.assertEqual(result.stderr, "")
                            continue
                        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                            item = archive.getinfo(target)
                            position = archive.start_dir
                            for central in archive.infolist():
                                if central.filename == target:
                                    break
                                nlen, elen, clen = struct.unpack_from("<HHH", raw, position + 28)
                                position += 46 + nlen + elen + clen
                        self.assertEqual(raw[position:position + 4], b"PK\x01\x02")
                        data = files[target]
                        crc, size, compressed = zlib.crc32(data), len(data), item.compress_size
                        # Keep local and central fields consistent, but report only
                        # the original prefix as the uncompressed STORED member.
                        struct.pack_into("<I", raw, position + 16, crc)
                        struct.pack_into("<I", raw, position + 24, size)
                        local = item.header_offset
                        nlen, elen = struct.unpack_from("<HH", raw, local + 26)
                        if streaming:
                            start = local + 30 + nlen + elen + compressed
                            self.assertEqual(raw[start:start + 4], b"PK\x07\x08")
                            struct.pack_into("<IQQ" if force_zip64 else "<III",
                                             raw, start + 4, crc, compressed, size)
                        else:
                            struct.pack_into("<I", raw, local + 14, crc)
                            if force_zip64:
                                extra = local + 30 + nlen
                                self.assertEqual(struct.unpack_from("<HH", raw, extra), (1, 16))
                                struct.pack_into("<QQ", raw, extra + 4, size, compressed)
                            else:
                                struct.pack_into("<II", raw, local + 18, compressed, size)
                        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                            item = archive.getinfo(target)
                            self.assertNotEqual(item.compress_size, item.file_size)
                            self.assertEqual({name: archive.read(name) for name in names}, files)
                        result = self.run_cli(raw)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertEqual(result.stderr.strip(),
                                         "Profile 14 artifact refused: ZIP STORED size mismatch")




    def test_reject_inflated_decoded_member_size(self):
        class Unseekable(io.BytesIO):
            def seek(self, *args):
                raise OSError("unseekable")

        original, names = fixture(zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            normal = {name: archive.read(name) for name in names}
        methods = [zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("bz2") is not None:
            methods.append(zipfile.ZIP_BZIP2)
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            for streaming in (False, True):
                for force_zip64 in (False, True):
                    for target in (None, *names):
                        with self.subTest(method=method, streaming=streaming,
                                          zip64=force_zip64, target=target):
                            files = normal.copy()
                            if target == "linux-direct-elf4.bin":
                                # Claim exactly 2 MiB, but provide one byte less.
                                # The receipts deliberately hash the shorter data.
                                files[target] = files[target][:-1]
                                files["SHA256SUMS.linux-direct.txt"] = (
                                    f"image-bytes {len(normal[target])}\n"
                                    f"image-sha256 {digest(files[target])}\n").encode()
                                files["SHA256SUMS.artifact"] = "".join(
                                    f"{digest(data)}  {name}\n" for name, data in files.items()
                                    if name != "SHA256SUMS.artifact").encode()
                            out = Unseekable() if streaming else io.BytesIO()
                            with zipfile.ZipFile(out, "w", compression=method) as archive:
                                for name, data in files.items():
                                    with archive.open(name, "w", force_zip64=force_zip64) as member:
                                        member.write(data)
                            raw = bytearray(out.getvalue())
                            if target is None:
                                result = self.run_cli(raw)
                                self.assertEqual(result.returncode, 0, result.stderr)
                                self.assertEqual(result.stderr, "")
                                continue
                            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                                item = archive.getinfo(target)
                                central = archive.start_dir
                                for entry in archive.infolist():
                                    if entry.filename == target:
                                        break
                                    nl, el, cl = struct.unpack_from("<HHH", raw, central + 28)
                                    central += 46 + nl + el + cl
                            self.assertEqual(raw[central:central + 4], b"PK\x01\x02")
                            local = item.header_offset
                            nl, el = struct.unpack_from("<HH", raw, local + 26)
                            size = item.file_size + 1
                            struct.pack_into("<I", raw, central + 24, size)
                            if streaming:
                                start = local + 30 + nl + el + item.compress_size
                                self.assertEqual(raw[start:start + 4], b"PK\x07\x08")
                                struct.pack_into("<Q" if force_zip64 else "<I", raw,
                                                 start + (16 if force_zip64 else 12), size)
                            elif force_zip64:
                                extra = local + 30 + nl
                                self.assertEqual(struct.unpack_from("<HH", raw, extra), (1, 16))
                                struct.pack_into("<Q", raw, extra + 4, size)
                            else:
                                struct.pack_into("<I", raw, local + 22, size)
                            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                                self.assertEqual(archive.getinfo("linux-direct-elf4.bin").file_size,
                                                 2 * 1024 * 1024)
                                self.assertEqual(archive.getinfo(target).file_size, size)
                                self.assertEqual({name: archive.read(name) for name in names}, files)
                            result = self.run_cli(raw)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertEqual(result.stderr.strip(),
                                             "Profile 14 artifact refused: ZIP decoded size mismatch")


    def test_reject_underreported_deflate_output(self):
        self.check_underreported_compressed_output(zipfile.ZIP_DEFLATED)

    @unittest.skipUnless(importlib.util.find_spec("bz2") is not None, "BZIP2 unavailable")
    def test_reject_underreported_bzip2_output(self):
        self.check_underreported_compressed_output(zipfile.ZIP_BZIP2)

    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_reject_underreported_lzma_output(self):
        self.check_underreported_compressed_output(zipfile.ZIP_LZMA)

    def check_underreported_compressed_output(self, method):
        class Unseekable(io.BytesIO):
            def seek(self, *args):
                raise OSError("unseekable")

        original, names = fixture(method)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            normal = {name: archive.read(name) for name in names}
        for streaming in (False, True):
            for force_zip64 in (False, True):
                for target in (None, *names):
                    with self.subTest(streaming=streaming, zip64=force_zip64, target=target):
                        out = Unseekable() if streaming else io.BytesIO()
                        with zipfile.ZipFile(out, "w", compression=method) as archive:
                            for name, data in normal.items():
                                with archive.open(name, "w", force_zip64=force_zip64) as member:
                                    member.write(data + (b"EXTRA" if name == target else b""))
                        raw = bytearray(out.getvalue())
                        if target is not None:
                            with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                                item = archive.getinfo(target)
                                central = archive.start_dir
                                for entry in archive.infolist():
                                    if entry.filename == target:
                                        break
                                    nl, el, cl = struct.unpack_from("<HHH", raw, central + 28)
                                    central += 46 + nl + el + cl
                            self.assertEqual(raw[central:central + 4], b"PK\x01\x02")
                            size, crc = len(normal[target]), zlib.crc32(normal[target])
                            local = item.header_offset
                            nl, el = struct.unpack_from("<HH", raw, local + 26)
                            struct.pack_into("<I", raw, central + 16, crc)
                            struct.pack_into("<I", raw, central + 24, size)
                            if streaming:
                                start = local + 30 + nl + el + item.compress_size
                                self.assertEqual(raw[start:start + 4], b"PK\x07\x08")
                                struct.pack_into("<I", raw, start + 4, crc)
                                struct.pack_into("<Q" if force_zip64 else "<I", raw,
                                                 start + (16 if force_zip64 else 12), size)
                            else:
                                struct.pack_into("<I", raw, local + 14, crc)
                                if force_zip64:
                                    self.assertEqual(struct.unpack_from("<HH", raw, local + 30 + nl), (1, 16))
                                    struct.pack_into("<Q", raw, local + 30 + nl + 4, size)
                                else:
                                    struct.pack_into("<I", raw, local + 22, size)
                        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                            self.assertEqual({name: archive.read(name) for name in names}, normal)
                        result = self.run_cli(raw)
                        if target is None:
                            self.assertEqual(result.returncode, 0, result.stderr)
                            self.assertEqual(result.stderr, "")
                        else:
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertEqual(result.stdout, "")
                            self.assertEqual(result.stderr.strip(),
                                             "Profile 14 artifact refused: ZIP decoded size mismatch")


    @unittest.skipUnless(importlib.util.find_spec("bz2") is not None, "BZIP2 unavailable")
    def test_reject_trailing_bzip2_stream_bytes(self):
        import bz2

        self.check_trailing_compressed_stream_bytes(
            zipfile.ZIP_BZIP2, (b"\0", bz2.compress(b""), b"\0" * 65536), "BZIP2")

    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_reject_trailing_lzma_stream_bytes(self):
        self.check_trailing_compressed_stream_bytes(
            zipfile.ZIP_LZMA, (b"\0", b"\0" * 65536), "LZMA")

    def test_multichunk_compressed_streams(self):
        # Deterministic high-entropy payload crosses multiple 64 KiB input reads.
        import random

        payload = random.Random(0).randbytes(192 * 1024)
        methods = [(zipfile.ZIP_DEFLATED, "DEFLATE")]
        if importlib.util.find_spec("bz2") is not None:
            methods.append((zipfile.ZIP_BZIP2, "BZIP2"))
        if importlib.util.find_spec("lzma") is not None:
            methods.append((zipfile.ZIP_LZMA, "LZMA"))
        for method, label in methods:
            with self.subTest(method=label):
                self.check_trailing_compressed_stream_bytes(
                    method, (b"\0", b"\0" * (64 * 1024 + 1)), label, map_payload=payload)
                self.check_missing_compressed_stream_end(method, label, map_payload=payload)

    def check_trailing_compressed_stream_bytes(self, method, trailers, label, *, map_payload=None):
        original, names = fixture(method) if map_payload is None else fixture(method, map_payload)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            normal = {name: archive.read(name) for name in names}
        targets = names if map_payload is None else ("linux-direct-elf4.map",)
        for target in targets:
            out = io.BytesIO()
            with zipfile.ZipFile(out, "w", compression=method) as archive:
                for name, data in normal.items():
                    if name != target:
                        archive.writestr(name, data)
                archive.writestr(target, normal[target])
            original = out.getvalue()
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                item = archive.getinfo(target)
                if map_payload is not None:
                    self.assertGreater(item.compress_size, 2 * 64 * 1024)
                central = directory = archive.start_dir
                for entry in archive.infolist():
                    if entry.filename == target:
                        break
                    nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
                    central += 46 + nl + el + cl
                self.assertEqual(original[central:central + 4], b"PK\x01\x02")
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            for trailer in trailers:
                with self.subTest(target=target, trailer_length=len(trailer)):
                    raw = bytearray(original[:directory] + trailer + original[directory:])
                    size = item.compress_size + len(trailer)
                    struct.pack_into("<I", raw, item.header_offset + 18, size)
                    struct.pack_into("<I", raw, central + len(trailer) + 20, size)
                    self.assertEqual(raw[-22:-18], b"PK\x05\x06")
                    struct.pack_into("<I", raw, len(raw) - 22 + 16, directory + len(trailer))
                    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                        self.assertEqual({name: archive.read(name) for name in names}, normal)
                    result = self.run_cli(raw)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(result.stderr.strip(),
                                     f"Profile 14 artifact refused: ZIP {label} trailing data")


    def test_reject_missing_deflate_stream_end(self):
        self.check_missing_compressed_stream_end(zipfile.ZIP_DEFLATED, "DEFLATE")

    @unittest.skipUnless(importlib.util.find_spec("bz2") is not None, "BZIP2 unavailable")
    def test_reject_missing_bzip2_stream_end(self):
        self.check_missing_compressed_stream_end(zipfile.ZIP_BZIP2, "BZIP2")

    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_reject_missing_lzma_stream_end(self):
        self.check_missing_compressed_stream_end(zipfile.ZIP_LZMA, "LZMA")

    def check_missing_compressed_stream_end(self, method, label, *, map_payload=None):
        original, names = fixture(method) if map_payload is None else fixture(method, map_payload)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            normal = {name: archive.read(name) for name in names}
        targets = names if map_payload is None else ("linux-direct-elf4.map",)
        for target in targets:
            with self.subTest(method=label, target=target):
                # Write the target last so changing compressed bytes does not
                # move other local headers. Repair sizes and directory offset.
                out = io.BytesIO()
                with zipfile.ZipFile(out, "w", compression=method) as archive:
                    for name, data in normal.items():
                        if name != target:
                            archive.writestr(name, data)
                    archive.writestr(target, normal[target])
                original = out.getvalue()
                with zipfile.ZipFile(io.BytesIO(original)) as archive:
                    item = archive.getinfo(target)
                    if map_payload is not None:
                        self.assertGreater(item.compress_size, 2 * 64 * 1024)
                    central = directory = archive.start_dir
                    for entry in archive.infolist():
                        if entry.filename == target:
                            break
                        nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
                        central += 46 + nl + el + cl
                self.assertEqual(original[central:central + 4], b"PK\x01\x02")
                self.assertEqual(original[-22:-18], b"PK\x05\x06")
                nl, el = struct.unpack_from("<HH", original, item.header_offset + 26)
                self.assertEqual(item.header_offset + 30 + nl + el + item.compress_size, directory)
                control = self.run_cli(original)
                self.assertEqual(control.returncode, 0, control.stderr)
                self.assertEqual(control.stderr, "")
                if method == zipfile.ZIP_DEFLATED:
                    # A sync flush emits all bytes but no final DEFLATE block.
                    encoder = zlib.compressobj(wbits=-15)
                    payload = encoder.compress(normal[target]) + encoder.flush(zlib.Z_SYNC_FLUSH)
                    start = directory - item.compress_size
                    raw = bytearray(original[:start] + payload + original[directory:])
                    size = len(payload)
                else:
                    raw = bytearray(original[:directory - 1] + original[directory:])
                    size = item.compress_size - 1
                delta = size - item.compress_size
                struct.pack_into("<I", raw, item.header_offset + 18, size)
                struct.pack_into("<I", raw, central + delta + 20, size)
                struct.pack_into("<I", raw, len(raw) - 22 + 16, directory + delta)
                # CRC and every decoded byte still match. Only the strict
                # raw-stream completion check can distinguish this archive.
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    self.assertEqual({name: archive.read(name) for name in names}, normal)
                result = self.run_cli(raw)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertEqual(result.stderr.strip(),
                                 f"Profile 14 artifact refused: incomplete ZIP {label} stream")


    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_reject_lzma_without_eos_flag(self):
        original, names = fixture(zipfile.ZIP_LZMA)
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            normal = {name: archive.read(name) for name in names}
            items = archive.infolist()
            directory = archive.start_dir
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertEqual(control.stderr, "")
        central = directory
        for item in items:
            with self.subTest(target=item.filename):
                self.assertTrue(item.flag_bits & 2)
                self.assertEqual(original[central:central + 4], b"PK\x01\x02")
                raw = bytearray(original)
                struct.pack_into("<H", raw, item.header_offset + 6, item.flag_bits & ~2)
                struct.pack_into("<H", raw, central + 8, item.flag_bits & ~2)
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    self.assertEqual({name: archive.read(name) for name in names}, normal)
                result = self.run_cli(raw)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertEqual(result.stderr.strip(),
                                 "Profile 14 artifact refused: ZIP LZMA end marker required")
                # Invalid properties must not reach the decoder when the framing is unsupported.
                corrupt = bytearray(raw)
                nl, el = struct.unpack_from("<HH", corrupt, item.header_offset + 26)
                corrupt[item.header_offset + 30 + nl + el + 4] = 0xff
                result = self.run_cli(corrupt)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertEqual(result.stderr.strip(),
                                 "Profile 14 artifact refused: ZIP LZMA end marker required")
                if item is items[-1]:
                    # A trailing byte used to evade strict validation when bit 1 was cleared.
                    raw = raw[:directory] + b"\0" + raw[directory:]
                    size = item.compress_size + 1
                    struct.pack_into("<I", raw, item.header_offset + 18, size)
                    struct.pack_into("<I", raw, central + 1 + 20, size)
                    struct.pack_into("<I", raw, len(raw) - 22 + 16, directory + 1)
                    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                        self.assertEqual({name: archive.read(name) for name in names}, normal)
                    result = self.run_cli(raw)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(result.stderr.strip(),
                                     "Profile 14 artifact refused: ZIP LZMA end marker required")
                nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
                central += 46 + nl + el + cl


    @unittest.skipUnless(importlib.util.find_spec("lzma") is not None, "LZMA unavailable")
    def test_lzma_preflight_covers_all_members_before_payload_reads(self):
        from lzma import LZMAError

        original, names = fixture(zipfile.ZIP_LZMA)
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertEqual(control.stderr, "")
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            items = archive.infolist()
            central = archive.start_dir
        first = items[0]
        self.assertEqual(first.filename, names[0])
        corrupt = bytearray(original)
        nl, el = struct.unpack_from("<HH", corrupt, first.header_offset + 26)
        corrupt[first.header_offset + 30 + nl + el + 4] = 0xff
        with zipfile.ZipFile(io.BytesIO(corrupt)) as archive:
            with self.assertRaises(LZMAError):
                archive.read(first.filename)
        result = self.run_cli(corrupt)
        self.assertEqual(result.returncode, 2, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertIn("Profile 14 artifact refused:", result.stderr)
        self.assertNotIn("ZIP LZMA end marker required", result.stderr)
        # Unsupported framing of a later member must win over an invalid
        # compressed payload in the first member: no payload read before preflight.
        for item in items:
            self.assertEqual(original[central:central + 4], b"PK\x01\x02")
            if item is not first:
                with self.subTest(target=item.filename):
                    self.assertTrue(item.flag_bits & 2)
                    raw = bytearray(corrupt)
                    struct.pack_into("<H", raw, item.header_offset + 6, item.flag_bits & ~2)
                    struct.pack_into("<H", raw, central + 8, item.flag_bits & ~2)
                    result = self.run_cli(raw)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(result.stderr.strip(),
                                     "Profile 14 artifact refused: ZIP LZMA end marker required")
            nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
            central += 46 + nl + el + cl


    def test_unsupported_compression_method_preflight(self):
        original, names = fixture(zipfile.ZIP_DEFLATED)
        control = self.run_cli(original)
        self.assertEqual(control.returncode, 0, control.stderr)
        self.assertEqual(control.stderr, "")
        with zipfile.ZipFile(io.BytesIO(original)) as archive:
            items = archive.infolist()
            central = archive.start_dir
        first = items[0]
        self.assertEqual(first.filename, names[0])
        # A corrupt first payload must not mask a later unsupported method.
        corrupt = bytearray(original)
        nl, el = struct.unpack_from("<HH", corrupt, first.header_offset + 26)
        offset = first.header_offset + 30 + nl + el
        corrupt[offset] = (corrupt[offset] & ~6) | 6
        with zipfile.ZipFile(io.BytesIO(corrupt)) as archive:
            with self.assertRaises(zlib.error):
                archive.read(first.filename)
        for item in items:
            self.assertEqual(original[central:central + 4], b"PK\x01\x02")
            for method in (20, 93, 99):
                with self.subTest(target=item.filename, method=method):
                    raw = bytearray(corrupt)
                    # Match both headers: this is not a method mismatch.
                    struct.pack_into("<H", raw, item.header_offset + 8, method)
                    struct.pack_into("<H", raw, central + 10, method)
                    result = self.run_cli(raw)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(result.stderr.strip(),
                                     "Profile 14 artifact refused: unsupported ZIP compression method")
            nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
            central += 46 + nl + el + cl


    def test_local_member_name_preflight(self):
        methods = [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("bz2") is not None:
            methods.append(zipfile.ZIP_BZIP2)
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                items = archive.infolist()
            self.assertEqual([item.filename for item in items], list(names))
            for item in items:
                with self.subTest(method=method, member=item.filename):
                    raw = bytearray(original)
                    if method == zipfile.ZIP_DEFLATED:
                        # A corrupt first compressed payload must not mask a
                        # mismatched local name of a later member.
                        first = items[0]
                        nl, el = struct.unpack_from("<HH", raw, first.header_offset + 26)
                        offset = first.header_offset + 30 + nl + el
                        raw[offset] = (raw[offset] & ~6) | 6
                        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                            with self.assertRaises(zlib.error):
                                archive.read(first.filename)
                    raw[item.header_offset + 30] ^= 1
                    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                        with self.assertRaises(zipfile.BadZipFile):
                            archive.open(item.filename)
                    result = self.run_cli(raw)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(result.stderr.strip(),
                                     "Profile 14 artifact refused: ZIP local member name mismatch")



    def test_unsupported_member_flags_preflight(self):
        methods = [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("bz2") is not None:
            methods.append(zipfile.ZIP_BZIP2)
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                items = archive.infolist()
                central = archive.start_dir
            self.assertEqual([item.filename for item in items], list(names))
            corrupt = bytearray(original)
            if method == zipfile.ZIP_DEFLATED:
                first = items[0]
                nl, el = struct.unpack_from("<HH", corrupt, first.header_offset + 26)
                offset = first.header_offset + 30 + nl + el
                corrupt[offset] = (corrupt[offset] & ~6) | 6
                with zipfile.ZipFile(io.BytesIO(corrupt)) as archive:
                    with self.assertRaises(zlib.error):
                        archive.read(first.filename)
            for item in items:
                self.assertEqual(original[central:central + 4], b"PK\x01\x02")
                for flag in (1, 32, 64):
                    with self.subTest(method=method, member=item.filename, flag=flag):
                        raw = bytearray(corrupt)
                        # Agree in both headers, so this is not a flag mismatch.
                        struct.pack_into("<H", raw, item.header_offset + 6, item.flag_bits | flag)
                        struct.pack_into("<H", raw, central + 8, item.flag_bits | flag)
                        result = self.run_cli(raw)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertEqual(result.stderr.strip(),
                                         "Profile 14 artifact refused: unsupported ZIP member flags")
                        # With only one header changed, disagreement must win
                        # regardless of which header has the unsupported bit.
                        for flag_offset in (item.header_offset + 6, central + 8):
                            with self.subTest(flag_offset=flag_offset):
                                raw = bytearray(corrupt)
                                struct.pack_into("<H", raw, flag_offset, item.flag_bits | flag)
                                result = self.run_cli(raw)
                                self.assertEqual(result.returncode, 2, result.stderr)
                                self.assertEqual(result.stdout, "")
                                self.assertEqual(result.stderr.strip(),
                                                 "Profile 14 artifact refused: ZIP flags mismatch")
                nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
                central += 46 + nl + el + cl



    def test_nonstreaming_member_range_preflight(self):
        methods = [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("bz2") is not None:
            methods.append(zipfile.ZIP_BZIP2)
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            original, names = fixture(method)
            control = self.run_cli(original)
            self.assertEqual(control.returncode, 0, control.stderr)
            self.assertEqual(control.stderr, "")
            with zipfile.ZipFile(io.BytesIO(original)) as archive:
                items = archive.infolist()
                central = archive.start_dir
            self.assertEqual([item.filename for item in items], list(names))
            offsets = sorted(item.header_offset for item in items)
            boundaries = dict(zip(offsets, offsets[1:] + [central]))
            corrupt = bytearray(original)
            if method == zipfile.ZIP_DEFLATED:
                first = items[0]
                nl, el = struct.unpack_from("<HH", corrupt, first.header_offset + 26)
                offset = first.header_offset + 30 + nl + el
                corrupt[offset] = (corrupt[offset] & ~6) | 6
                with zipfile.ZipFile(io.BytesIO(corrupt)) as archive:
                    with self.assertRaises(zlib.error):
                        archive.read(first.filename)
            for item in items:
                with self.subTest(method=method, member=item.filename):
                    self.assertEqual(original[central:central + 4], b"PK\x01\x02")
                    self.assertFalse(item.flag_bits & 8)
                    raw = bytearray(corrupt)
                    nl, el = struct.unpack_from("<HH", raw, item.header_offset + 26)
                    start = item.header_offset + 30 + nl + el
                    size = boundaries[item.header_offset] - start + 1
                    self.assertGreater(size, item.compress_size)
                    # Agree in both headers; the only structural defect is overlap.
                    struct.pack_into("<I", raw, item.header_offset + 18, size)
                    struct.pack_into("<I", raw, central + 20, size)
                    if method == zipfile.ZIP_STORED:
                        struct.pack_into("<I", raw, item.header_offset + 22, size)
                        struct.pack_into("<I", raw, central + 24, size)
                    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                        with self.assertRaisesRegex(zipfile.BadZipFile, "Overlapped entries"):
                            archive.open(item.filename)
                    result = self.run_cli(raw)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(result.stderr.strip(),
                                     "Profile 14 artifact refused: ZIP member range overlap")
                nl, el, cl = struct.unpack_from("<HHH", original, central + 28)
                central += 46 + nl + el + cl


    def test_nonstreaming_member_padding(self):
        methods = [zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]
        if importlib.util.find_spec("bz2") is not None:
            methods.append(zipfile.ZIP_BZIP2)
        if importlib.util.find_spec("lzma") is not None:
            methods.append(zipfile.ZIP_LZMA)
        for method in methods:
            with self.subTest(method=method):
                original, names = fixture(method)
                with zipfile.ZipFile(io.BytesIO(original)) as archive:
                    items = archive.infolist()
                    central = archive.start_dir
                    payloads = [archive.read(name) for name in names]
                offsets = sorted(item.header_offset for item in items)
                boundaries = offsets[1:] + [central]
                padding = b"\x00gap\xff"
                raw = bytearray(original)
                # Insert a gap after each member, including the last one.
                for boundary in reversed(boundaries):
                    raw[boundary:boundary] = padding
                directory = central + len(boundaries) * len(padding)
                position = directory
                for item in items:
                    self.assertEqual(raw[position:position + 4], b"PK\x01\x02")
                    shift = sum(boundary <= item.header_offset for boundary in boundaries) * len(padding)
                    struct.pack_into("<I", raw, position + 42, item.header_offset + shift)
                    nl, el, cl = struct.unpack_from("<HHH", raw, position + 28)
                    position += 46 + nl + el + cl
                self.assertEqual(raw[position:position + 4], b"PK\x05\x06")
                struct.pack_into("<I", raw, position + 16, directory)
                with zipfile.ZipFile(io.BytesIO(raw)) as archive:
                    self.assertEqual([archive.read(name) for name in names], payloads)
                    updated = archive.infolist()
                    ends = sorted(item.header_offset for item in updated)[1:] + [archive.start_dir]
                    for item, boundary in zip(sorted(updated, key=lambda entry: entry.header_offset), ends):
                        nl, el = struct.unpack_from("<HH", raw, item.header_offset + 26)
                        end = item.header_offset + 30 + nl + el + item.compress_size
                        self.assertEqual(raw[end:boundary], padding)
                result = self.run_cli(raw)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("pinned_kernel_replay=not-run-kernel-unavailable", result.stdout)
                self.assertEqual(result.stderr, "")


if __name__ == "__main__":
    unittest.main()
