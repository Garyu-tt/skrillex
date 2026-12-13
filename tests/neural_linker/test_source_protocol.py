# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import struct
import subprocess
import unittest

from tools.neural_linker.source import SOURCE_BYTE_LIMIT


ROOT = Path(__file__).resolve().parents[2]
CERTIFIER = Path(os.environ.get(
    "SKR_NEURAL_SOURCE_CERTIFIER",
    str(ROOT / "build" / "neural-source-certify"),
))


def certifier_executable() -> Path:
    candidates = ([CERTIFIER.with_suffix(".exe"), CERTIFIER]
                  if os.name == "nt" and not CERTIFIER.suffix else [CERTIFIER])
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise AssertionError(f"source certifier is missing: {CERTIFIER}")


class SourceCertifierProtocolTests(unittest.TestCase):
    def test_malformed_binary_envelopes_fail_without_authority_payload(self):
        def header(guest_pc: int, source_size: int) -> bytes:
            return b"SKRNSRC1" + struct.pack("<QI", guest_pc, source_size)

        cases = {
            "truncated_magic": b"SKRNSR",
            "bad_magic": b"BADMAGIC" + struct.pack("<QI", 0, 1) + b"\x90",
            "zero_length": header(0, 0),
            "oversized_length": header(0, SOURCE_BYTE_LIMIT + 1),
            "incomplete_body": header(0, 2) + b"\x90",
            "trailing_byte": header(0, 1) + b"\x90\x00",
        }
        executable = certifier_executable()
        for name, request in cases.items():
            with self.subTest(name=name):
                completed = subprocess.run(
                    [str(executable)], input=request, capture_output=True,
                    check=False, timeout=10,
                )
                self.assertEqual(completed.returncode, 1)
                self.assertEqual(completed.stdout, b"")
                self.assertEqual(completed.stderr, b"")


if __name__ == "__main__":
    unittest.main()
