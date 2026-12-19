# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the real MOV moffs oracle CLI with ambiguous catalog documents."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_moffs_oracle import forms


class MoffsJsonCliTests(unittest.TestCase):
    def test_duplicate_keys_rejected_at_any_level(self):
        clean = json.dumps({"forms": forms()}, separators=(",", ":"))
        cases = [
            clean.replace('"forms":', '"forms":[],"forms":', 1),
            clean.replace('"id":', '"id":"bad","id":', 1),
            clean.replace('"16":16', '"16":32,"16":16', 1),
            clean.replace('"16":16', r'"\u00316":32,"16":16', 1),
            clean.replace('"access":', '"access":"bad","access":', 1),
        ]
        with tempfile.TemporaryDirectory() as temp:
            catalog = Path(temp) / "catalog.json"
            command = [sys.executable, str(Path(__file__).with_name("check_moffs_bytes.py")), str(catalog)]
            for data in cases:
                with self.subTest(data=data[:200]):
                    self.assertNotEqual(data, clean)
                    catalog.write_text(data, encoding="utf-8")
                    result = subprocess.run(command, capture_output=True, text=True, check=False)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("duplicate catalog JSON key", result.stderr)
                    self.assertNotIn("assembler comparisons", result.stdout)
            catalog.write_text(clean, encoding="utf-8")
            result = subprocess.run(command, capture_output=True, text=True, check=True)
            self.assertIn("40 assembler comparisons across 4 MOV moffs forms", result.stdout)

    def test_nonstandard_json_constants_rejected_even_in_unused_metadata(self):
        clean = json.dumps({"forms": forms()}, separators=(",", ":"))
        with tempfile.TemporaryDirectory() as temp:
            catalog = Path(temp) / "catalog.json"
            command = [sys.executable, str(Path(__file__).with_name("check_moffs_bytes.py")), str(catalog)]
            for value in ("NaN", "Infinity", "-Infinity"):
                for data in ('{"extra":' + value + ',' + clean[1:],
                             clean.replace('"id":', '"extra":' + value + ',"id":', 1)):
                    with self.subTest(value=value, data=data[:80]):
                        catalog.write_text(data, encoding="utf-8")
                        result = subprocess.run(command, capture_output=True, text=True, timeout=30)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn("invalid catalog JSON constant", result.stderr)
                        self.assertNotIn("assembler comparisons", result.stdout)
            catalog.write_text('{"extra":"NaN",' + clean[1:], encoding="utf-8")
            result = subprocess.run(command, capture_output=True, text=True, check=True, timeout=30)
            self.assertIn("40 assembler comparisons", result.stdout)
