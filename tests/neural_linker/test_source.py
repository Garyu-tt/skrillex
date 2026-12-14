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
        for token in (b"0.0", b"-0.0", b"1.5", b"1e0", b"1E+1",
                      b"1e9999", b"-1e9999", b"1e-9999",
                      b"0." + b"9" * 10000):
            for data in (b'{"value":' + token + b'}',
                         b'{"nested":[{"value":' + token + b'}]}'):
                with self.subTest(token=token[:40], nested=data.startswith(b'{"nested"')):
                    with self.assertRaisesRegex(
                            SourceCertificateError, "floating-point number"):
                        _decode_result(data)
        for data, expected in (
                (b'{"value":0}', {"value": 0}),
                (b'{"value":18446744073709551615}', {"value": (1 << 64) - 1}),
                (b'{"value":-1}', {"value": -1}),
                (b'{"value":"1e9999"}', {"value": "1e9999"}),
                (b'{"nested":[0,1,null]}', {"nested": [0, 1, None]})):
            with self.subTest(data=data):
                self.assertEqual(_decode_result(data), expected)

    def test_direct_certificate_validation_checks_source_input(self):
        guest_pc = 0x1000
        valid = probe_x64_source(ABSORPTION, guest_pc, CERTIFIER)
        self.assertEqual(valid["status"], "certified")
        for invalid in (bytearray(ABSORPTION), memoryview(ABSORPTION),
                        "bytes", None, b"", b"x" * 961, False, 1):
            with self.subTest(source_type=type(invalid)):
                with self.assertRaisesRegex(SourceCertificateError,
                                            "bounded nonempty bytes"):
                    validate_x64_certificate(valid, invalid, guest_pc)
        for invalid in (float(guest_pc), True, False, str(guest_pc), None,
                        -1, (1 << 64) - 2, 1 << 64):
            with self.subTest(guest_pc=invalid):
                with self.assertRaisesRegex(SourceCertificateError,
                                            "64-bit range"):
                    validate_x64_certificate(valid, ABSORPTION, invalid)
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)

    def test_source_input_requires_exact_builtin_bytes(self):
        class Plain(bytes):
            pass

        class LyingLength(bytes):
            def __len__(self):
                return 1

        class ThrowingLength(bytes):
            def __len__(self):
                raise AssertionError("source length hook invoked")

        class ThrowingConcat(bytes):
            def __radd__(self, other):
                raise AssertionError("source concatenation hook invoked")

        for invalid in (Plain(ABSORPTION), LyingLength(b""),
                        LyingLength(b"x" * 961), ThrowingLength(ABSORPTION),
                        ThrowingConcat(ABSORPTION)):
            with self.subTest(source_type=type(invalid)):
                with self.assertRaisesRegex(SourceCertificateError,
                                            "bounded nonempty bytes"):
                    probe_x64_source(invalid, 0x1000, CERTIFIER)
                with self.assertRaisesRegex(SourceCertificateError,
                                            "bounded nonempty bytes"):
                    validate_x64_certificate(None, invalid, 0x1000)
        valid = probe_x64_source(ABSORPTION, 0x1000, CERTIFIER)
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, 0x1000), valid)

    def test_direct_deferred_validation_checks_source_size(self):
        class IntSubclass(int):
            def __ge__(self, other):
                raise AssertionError("source size comparison invoked")

        raw = {"format": "skrillex.x64-neural-source-certificate.v1",
               "status": "deferred", "reason": "partial-input",
               "lift_status": "unsupported", "lift_end": 0,
               "bytes_consumed": 0, "needs_more": 0, "stop_offset": 0,
               "failing_usir_instruction": None}
        for size in (False, True, 0, -1, 961, 1 << 64, 1.0,
                     float("inf"), float("nan"), None, "1", IntSubclass(1)):
            with self.subTest(size=size):
                with self.assertRaisesRegex(
                        SourceCertificateError, "source size is outside"):
                    validate_x64_deferred(raw, size)
        for size in (1, 960):
            self.assertEqual(validate_x64_deferred(raw, size), raw)


    def test_direct_deferred_requires_exact_builtin_strings(self):
        class Plain(str):
            pass

        class Hooked(str):
            def __eq__(self, other):
                raise AssertionError("comparison hook invoked")

            def __ne__(self, other):
                raise AssertionError("comparison hook invoked")

            def __len__(self):
                raise AssertionError("length hook invoked")

            __hash__ = str.__hash__

        raw = {"format": "skrillex.x64-neural-source-certificate.v1",
               "status": "deferred", "reason": "partial-input",
               "lift_status": "unsupported", "lift_end": 0,
               "bytes_consumed": 0, "needs_more": 0, "stop_offset": 0,
               "failing_usir_instruction": None}
        for field in ("format", "status", "reason", "lift_status"):
            for kind in (Plain, Hooked):
                with self.subTest(field=field, kind=kind):
                    changed = {**raw, field: kind(raw[field])}
                    with self.assertRaisesRegex(SourceCertificateError,
                                                "source identity is invalid"):
                        validate_x64_deferred(changed, 1)
        for field in raw:
            with self.subTest(key=field):
                changed = {Plain(key) if key == field else key: value
                           for key, value in raw.items()}
                with self.assertRaisesRegex(SourceCertificateError,
                                            "unknown fields"):
                    validate_x64_deferred(changed, 1)
        for size in (1, 960):
            self.assertEqual(validate_x64_deferred(raw, size), raw)

    def test_direct_certificate_envelope_requires_plain_strings(self):
        class EqualityAlias:
            def __ne__(self, other):
                return False

        class ThrowingEquality:
            def __ne__(self, other):
                raise AssertionError("envelope comparison invoked")

        class PlainString(str):
            pass

        class GuardedKey(str):
            __hash__ = str.__hash__

            def __eq__(self, other):
                raise AssertionError("envelope key comparison invoked")

        # An empty certificate should reach only the next structural check.
        raw = {"format": "skrillex.x64-neural-source-certificate.v1",
               "status": "certified", "certificate": {}}
        for field in ("format", "status"):
            for value in (EqualityAlias(), ThrowingEquality(),
                          PlainString(raw[field]), None, True, 1):
                with self.subTest(field=field, value_type=type(value)):
                    changed = dict(raw, **{field: value})
                    with self.assertRaisesRegex(
                            SourceCertificateError, "envelope is invalid"):
                        validate_x64_certificate(changed, ABSORPTION, 0x1000)
        for field in raw:
            for key_type in (PlainString, GuardedKey):
                with self.subTest(field=field, key_type=key_type):
                    changed = {key_type(k) if k == field else k: v
                               for k, v in raw.items()}
                    with self.assertRaisesRegex(
                            SourceCertificateError, "envelope is invalid"):
                        validate_x64_certificate(changed, ABSORPTION, 0x1000)
        with self.assertRaisesRegex(
                SourceCertificateError, "certificate has unknown fields"):
            validate_x64_certificate(raw, ABSORPTION, 0x1000)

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
