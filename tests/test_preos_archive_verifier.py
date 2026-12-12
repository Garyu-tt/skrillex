#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import io
from pathlib import Path
import struct
import sys
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.verify_preos_archive import CLOSED_OBJECT, OBJECT, PAYLOADS, sha256, verify

HEAD = "1" * 40
BUILT = "3" * 40


def fixture(entry=0, change_report=False, source=HEAD, built=BUILT, *,
            closed=False, undefined=b'', core=None):
    obj = bytearray(64)
    obj[:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HHIQ", obj, 16, 1, 183, 1, entry)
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

    def test_closed_requires_closed_core_marker(self):
        archive, _ = fixture(closed=True, core="amd64-only")
        with self.assertRaisesRegex(ValueError, "unexpected build metadata: CORE"):
            verify(archive, sha256(archive), HEAD, closed=True)


if __name__ == "__main__":
    unittest.main()
