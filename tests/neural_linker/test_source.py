# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import os
from pathlib import Path
import struct
import subprocess
import unittest

from tools.neural_linker.source import (
    SourceCertificateError,
    probe_x64_source,
    validate_x64_certificate,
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

    def test_certificate_numeric_identity_fields_require_integers(self):
        fields = ("abi_version", "source_byte_count", "guest_pc",
                  "next_pc", "width")
        for pc in (0, 1, 0x400000):
            valid = probe_x64_source(ABSORPTION, pc, CERTIFIER)
            self.assertEqual(validate_x64_certificate(valid, ABSORPTION, pc),
                             valid)
            for field in fields:
                with self.subTest(pc=pc, field=field, kind="float"):
                    changed = deepcopy(valid)
                    changed["certificate"][field] = float(
                        changed["certificate"][field])
                    with self.assertRaises(SourceCertificateError):
                        validate_x64_certificate(changed, ABSORPTION, pc)
            for field in ("abi_version", "guest_pc"):
                if valid["certificate"][field] not in (0, 1):
                    continue
                with self.subTest(pc=pc, field=field, kind="bool"):
                    changed = deepcopy(valid)
                    changed["certificate"][field] = bool(
                        changed["certificate"][field])
                    with self.assertRaises(SourceCertificateError):
                        validate_x64_certificate(changed, ABSORPTION, pc)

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
