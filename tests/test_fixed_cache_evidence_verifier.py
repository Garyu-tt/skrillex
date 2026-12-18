# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

EVIDENCE = Path(__file__).resolve().parents[1] / "docs/evidence"
DIAGNOSTICS = "p1-fixed-cache-diagnostics-20261218"
AUDIT = "p1-s31-cache-audit-20261218"


class EvidenceVerifierTests(unittest.TestCase):
    def test_receipt_mismatch_rejected_with_and_without_optimization(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in (DIAGNOSTICS, AUDIT):
                shutil.copytree(EVIDENCE / name, root / name)
            script = root / DIAGNOSTICS / "verify_saved_evidence.py"
            def run(flags):
                return subprocess.run([sys.executable, *flags, str(script)],
                                      capture_output=True, text=True, timeout=15)
            for flags in ([], ["-O"]):
                result = run(flags)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertTrue(json.loads(result.stdout)["pass"])
            receipt = script.parent / "export-receipt.json"
            data = json.loads(receipt.read_text())
            data["qualification_sha256"] = "0" * 64
            receipt.write_text(json.dumps(data))
            for flags in ([], ["-O"]):
                with self.subTest(flags=flags):
                    result = run(flags)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"pass": true', result.stdout)


if __name__ == "__main__":
    unittest.main()
