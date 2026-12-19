#!/usr/bin/env python3
"""Verify that evidence checks remain active with Python optimization."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

EVIDENCE = Path(__file__).resolve().parents[1] / "docs" / "evidence"
FIXTURE = "p1-fixed-cache-diagnostics-20261218"
AUDIT = "p1-s31-cache-audit-20261218"


class SavedEvidenceTests(unittest.TestCase):
    def test_normal_and_optimized_reject_changed_receipt(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in (FIXTURE, AUDIT):
                shutil.copytree(EVIDENCE / name, root / name)
            script = root / FIXTURE / "verify_saved_evidence.py"
            receipt = root / FIXTURE / "export-receipt.json"

            def run(optimized):
                flags = ["-O"] if optimized else []
                return subprocess.run(
                    [sys.executable, *flags, str(script)],
                    capture_output=True, text=True, timeout=30,
                )

            for optimized in (False, True):
                with self.subTest(optimized=optimized, corrupted=False):
                    result = run(optimized)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertTrue(json.loads(result.stdout)["pass"])
            data = json.loads(receipt.read_text(encoding="utf-8"))
            data["qualification_bytes"] += 1
            receipt.write_text(json.dumps(data), encoding="utf-8")
            for optimized in (False, True):
                with self.subTest(optimized=optimized, corrupted=True):
                    result = run(optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"pass": true', result.stdout)


if __name__ == "__main__":
    unittest.main()
