#!/usr/bin/env python3
"""Run saved-evidence positive and negative controls in both Python modes."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent


class EvidenceTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="skr-cache-evidence-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.packet = self.root / HERE.name
        shutil.copytree(HERE, self.packet)
        shutil.copytree(HERE.parent / "p1-s31-cache-audit-20261218",
                        self.root / "p1-s31-cache-audit-20261218")

    def check_both(self, expected):
        for flags in ([], ["-O"]):
            with self.subTest(flags=flags):
                result = subprocess.run(
                    [sys.executable, *flags, "-B", str(self.packet / "verify_saved_evidence.py")],
                    capture_output=True, text=True, timeout=15)
                self.assertEqual(result.returncode == 0, expected, result.stderr)
                if expected:
                    self.assertIs(json.loads(result.stdout)["pass"], True)
                else:
                    self.assertNotIn('"pass": true', result.stdout)

    def test_original_evidence(self):
        self.check_both(True)

    def test_corrupt_receipt(self):
        path = self.packet / "export-receipt.json"
        data = json.loads(path.read_bytes())
        data["qualification_sha256"] = "0" * 64
        path.write_text(json.dumps(data))
        self.check_both(False)

    def test_resealed_false_physical_claim(self):
        path = self.packet / "qualification.json"
        data = json.loads(path.read_bytes())
        for rec in data["records"]:
            if rec["path"] == "qualification-01/result.json":
                result = json.loads(rec["text"])
                result["physical_execution"] = True
                rec["text"] = json.dumps(result)
                raw = rec["text"].encode()
                rec.update(bytes=len(raw), sha256=hashlib.sha256(raw).hexdigest())
                break
        else:
            self.fail("missing result record")
        raw = json.dumps(data).encode()
        path.write_bytes(raw)
        digest = hashlib.sha256(raw).hexdigest()
        for filename in ("export-receipt.json", "qualification-review.json"):
            receipt = self.packet / filename
            value = json.loads(receipt.read_bytes())
            value["qualification_sha256"] = digest
            if filename == "export-receipt.json":
                value["qualification_bytes"] = len(raw)
            receipt.write_text(json.dumps(value))
        self.check_both(False)

    def test_corrupt_audit_receipt(self):
        path = self.root / "p1-s31-cache-audit-20261218" / "audit-packet.json"
        data = json.loads(path.read_bytes())
        data["sha256"] = "0" * 64
        path.write_text(json.dumps(data))
        self.check_both(False)


if __name__ == "__main__":
    unittest.main()
