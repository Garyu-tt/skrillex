# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject type-confused arithmetic evidence; no arithmetic execution claimed."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

SPEC = importlib.util.spec_from_file_location(
    "verify_softfloat_evidence",
    Path(__file__).resolve().parents[1] / "tools/verify_softfloat_evidence.py",
)
verify = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(verify)


class ResultTypes(unittest.TestCase):
    def test_exact_types(self):
        original = json.loads((verify.EVIDENCE / "host-oracle.stdout").read_text())
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "result"
            path.write_text(json.dumps(original))
            verify.check_result(path, True)
            for field, bad in (
                ("native_oracle", 1), ("native_oracle", 1.0),
                ("masked_cases", 207360.0), ("controls", 16.0),
                ("concurrent_calls", 200000.0),
            ):
                with self.subTest(field=field, bad=bad):
                    path.write_text(json.dumps(dict(original, **{field: bad})))
                    with self.assertRaises(ValueError):
                        verify.check_result(path, True)
            original["native_oracle"] = False
            path.write_text(json.dumps(original))
            verify.check_result(path, False)
            path.write_text(json.dumps(dict(original, native_oracle=0)))
            with self.assertRaises(ValueError):
                verify.check_result(path, False)


if __name__ == "__main__":
    unittest.main()
