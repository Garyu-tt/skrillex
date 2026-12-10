# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression for bounded reads of the fixed-size A64 oracle words."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import check_a64_alu_catalog as oracle


class OracleBoundedRead(unittest.TestCase):
    def test_read_uses_expected_size_plus_one(self):
        expected = 4 * len(list(oracle.cases()))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "words.bin"
            for size in (0, expected - 1, expected, expected + 1, 1024 * 1024):
                with self.subTest(size=size):
                    path.write_bytes(b"x" * size)
                    with patch.object(Path, "read_bytes", side_effect=AssertionError("unbounded read")):
                        self.assertEqual(oracle.read_oracle_bytes(path), b"x" * min(size, expected + 1))

    def test_cli_rejects_wrong_lengths_without_evidence(self):
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{"path": ["A64", name], "id": f"a64:{word:024x}",
                 "fixed_bits": {"mask": 0xffffffff, "value": word},
                 "target_state": "unclassified"}
                for (name, _), word in zip(oracle.cases(), words)]
        data = b"".join(word.to_bytes(4, "little") for word in words)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, emitted, assembled = (root / name for name in ("catalog.json", "emitted.bin", "assembled.bin"))
            catalog.write_text(json.dumps({"forms": rows}), encoding="utf-8")
            def run(left, right):
                emitted.write_bytes(left)
                assembled.write_bytes(right)
                return subprocess.run([sys.executable, str(Path(oracle.__file__).resolve()),
                                       str(catalog), str(emitted), str(assembled)],
                                      capture_output=True, text=True, timeout=10)
            for wrong in (data[:-1], data + b"x", data + b"x" * (1024 * 1024)):
                for left, right in ((wrong, data), (data, wrong), (wrong, wrong)):
                    with self.subTest(left=len(left), right=len(right)):
                        result = run(left, right)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, "")
            result = run(data, data)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(len(result.stdout.splitlines()), len(words))


if __name__ == "__main__":
    unittest.main()
