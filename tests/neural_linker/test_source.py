# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import os
from pathlib import Path
import struct
import subprocess
import unittest

from tools.neural_linker.source import (
    SourceCertificateError,
    _decode_result,
    probe_x64_source,
    validate_x64_certificate,
    validate_x64_deferred,
    SOURCE_BYTE_LIMIT,
)


ROOT = Path(__file__).resolve().parents[2]
CERTIFIER = Path(os.environ.get(
    "SKR_NEURAL_SOURCE_CERTIFIER",
    str(ROOT / "build" / "neural-source-certify"),
))
ABSORPTION = bytes.fromhex("4889f84821f04809f84821f0")


def certifier_executable() -> Path:
    candidates = ([CERTIFIER.with_suffix(".exe"), CERTIFIER]
                  if os.name == "nt" and not CERTIFIER.suffix else [CERTIFIER])
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise AssertionError(f"source certifier is missing: {CERTIFIER}")


class SourceBoundaryTests(unittest.TestCase):
    def test_lift_stop_byte_offset_is_not_a_usir_instruction_index(self):
        source = bytes.fromhex("48c7c005000000") * 10 + bytes.fromhex("0f0b")
        result = probe_x64_source(source, 0x1000, CERTIFIER)
        self.assertEqual(result["status"], "deferred")
        self.assertEqual(result["reason"], "partial-input")
        self.assertEqual(result["bytes_consumed"], 70)
        self.assertEqual(result["stop_offset"], 70)
        self.assertIsNone(result["failing_usir_instruction"])

    def test_zero_input_slice_is_machine_readable_deferred_work(self):
        source = bytes.fromhex("48c7c0000000004883e000")
        result = probe_x64_source(source, 0x2000, CERTIFIER)
        self.assertEqual(result["status"], "deferred")
        self.assertEqual(result["reason"], "no-inputs")
        self.assertEqual(result["stop_offset"], len(source))
        self.assertIsInstance(result["failing_usir_instruction"], int)

    def test_certificate_integer_identity_fields_reject_nonintegers(self):
        guest_pc = 0x1000
        valid = probe_x64_source(ABSORPTION, guest_pc, CERTIFIER)
        self.assertEqual(valid["status"], "certified")
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)
        for field in ("abi_version", "source_byte_count", "guest_pc",
                      "next_pc", "width"):
            value = valid["certificate"][field]
            for invalid in (float(value), str(value), None, True, False):
                with self.subTest(field=field, invalid=invalid):
                    changed = deepcopy(valid)
                    changed["certificate"][field] = invalid
                    with self.assertRaises(SourceCertificateError):
                        validate_x64_certificate(changed, ABSORPTION, guest_pc)
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)

    def test_source_json_integer_conversion_is_bounded(self):
        for digits in (21, 100, 4301, 10000):
            for sign in (b"", b"-"):
                with self.subTest(digits=digits, sign=sign):
                    data = b'{"value":' + sign + b"9" * digits + b"}"
                    with self.assertRaisesRegex(
                            SourceCertificateError, "integer exceeds 20 digits"):
                        _decode_result(data)
        for token in (b"0", b"1", b"-1", b"18446744073709551615",
                      b"-18446744073709551615"):
            with self.subTest(token=token):
                self.assertEqual(
                    _decode_result(b'{"value":' + token + b"}"),
                    {"value": int(token)})

    def test_source_json_rejects_floating_point_tokens(self):
        for token in (b"0.0", b"-0.0", b"1.25", b"1e0", b"1E+2",
                      b"-1e-9999", b"1e9999", b"-1e9999"):
            for template in (b'{"value":%s}', b'{"graph":{"nodes":[%s]}}'):
                with self.subTest(token=token, template=template):
                    with self.assertRaisesRegex(
                            SourceCertificateError, "floating-point number"):
                        _decode_result(template % token)
        for token in (b"0", b"-1", b"18446744073709551615"):
            with self.subTest(token=token):
                self.assertEqual(
                    _decode_result(b'{"value":' + token + b"}"),
                    {"value": int(token)})
        self.assertEqual(
            _decode_result(b'{"value":"1e9999","other":null}'),
            {"value": "1e9999", "other": None})

    def test_direct_certificate_validation_requires_valid_source_request(self):
        guest_pc = 1
        valid = probe_x64_source(ABSORPTION, guest_pc, CERTIFIER)
        self.assertEqual(valid["status"], "certified")
        for data in (b"", b"x" * (SOURCE_BYTE_LIMIT + 1),
                     bytearray(ABSORPTION), memoryview(ABSORPTION), None):
            with self.subTest(data_type=type(data)):
                with self.assertRaisesRegex(
                        SourceCertificateError, "bounded nonempty bytes"):
                    validate_x64_certificate(valid, data, guest_pc)
        for pc in (True, False, float(guest_pc), "1", None, -1,
                   (1 << 64) - 1, 1 << 64):
            with self.subTest(pc=pc):
                with self.assertRaisesRegex(SourceCertificateError, "64-bit range"):
                    validate_x64_certificate(valid, ABSORPTION, pc)
        self.assertEqual(validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)

    def test_direct_deferred_validation_requires_bounded_integer_size(self):
        source = bytes.fromhex("48c7c0000000004883e000")
        valid = probe_x64_source(source, 0x2000, CERTIFIER)
        self.assertEqual(valid["status"], "deferred")
        for size in (True, False, float(len(source)), float("nan"),
                     float("inf"), str(len(source)), None, -1, 0,
                     SOURCE_BYTE_LIMIT + 1, 1 << 64):
            with self.subTest(size=size):
                with self.assertRaisesRegex(
                        SourceCertificateError, "deferred source size"):
                    validate_x64_deferred(valid, size)
        self.assertEqual(validate_x64_deferred(valid, len(source)), valid)
        self.assertEqual(validate_x64_deferred(valid, SOURCE_BYTE_LIMIT), valid)
        with self.assertRaises(SourceCertificateError):
            validate_x64_deferred(valid, len(source) - 1)

    def test_source_json_document_boundary(self):
        for data, diagnostic in (
                (b"", "invalid size"),
                (b"{}" + b" " * (64 * 1024 - 1), "invalid size"),
                (b'{"key":"\xff"}', "invalid JSON"),
                (b'\xef\xbb\xbf{}', "invalid JSON"),
                (b'{}{}', "invalid JSON"),
                (b'{"x":1,"x":2}', "duplicate source JSON key"),
                (br'{"x":1,"\u0078":2}', "duplicate source JSON key"),
                (br'{"graph":{"x":1,"\u0078":2}}', "duplicate source JSON key"),
                (b'{"x":NaN}', "invalid source JSON constant"),
                (b'{"x":Infinity}', "invalid source JSON constant"),
                (b'{"x":-Infinity}', "invalid source JSON constant"),
                (b'[]', "must be an object"),
                (b'null', "must be an object"),
                (b'1', "must be an object"),
                (b'"{}"', "must be an object"),
        ):
            with self.subTest(data=data[:80]):
                with self.assertRaisesRegex(SourceCertificateError, diagnostic):
                    _decode_result(data)
        self.assertEqual(_decode_result(b'{}' + b' ' * (64 * 1024 - 2)), {})
        self.assertEqual(_decode_result(b' \r\n{}\t '), {})
        self.assertEqual(_decode_result(br'{"x":1,"nested":{"\u0078":2}}'),
                         {"x": 1, "nested": {"x": 2}})
        self.assertEqual(_decode_result(b'{"x":"NaN"}'), {"x": "NaN"})

    def test_next_pc_must_remain_representable(self):
        maximum = (1 << 64) - 1
        last_valid_pc = maximum - len(ABSORPTION)
        result = probe_x64_source(ABSORPTION, last_valid_pc, CERTIFIER)
        self.assertEqual(result["certificate"]["next_pc"], maximum)

        invalid_pc = last_valid_pc + 1
        with self.assertRaisesRegex(SourceCertificateError, "64-bit range"):
            probe_x64_source(ABSORPTION, invalid_pc, CERTIFIER)

        request = (b"SKRNSRC1" +
                   struct.pack("<QI", invalid_pc, len(ABSORPTION)) +
                   ABSORPTION)
        completed = subprocess.run(
            [str(certifier_executable())], input=request, capture_output=True,
            check=False,
        )
        self.assertEqual(completed.returncode, 1)
        self.assertEqual(completed.stdout, b"")
        self.assertEqual(completed.stderr, b"")


if __name__ == "__main__":
    unittest.main()
