# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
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


    def test_duplicate_command_cannot_replace_required_command(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in (DIAGNOSTICS, AUDIT):
                shutil.copytree(EVIDENCE / name, root / name)
            folder = root / DIAGNOSTICS
            script = folder / "verify_saved_evidence.py"
            packet_file = folder / "qualification.json"
            packet = json.loads(packet_file.read_bytes())
            record = next(r for r in packet["records"]
                          if r["path"] == "qualification-01/result.json")
            result = json.loads(record["text"])
            result["records"][1] = dict(result["records"][0])
            raw = json.dumps(result).encode("utf-8")
            record.update(text=raw.decode(), bytes=len(raw),
                          sha256=hashlib.sha256(raw).hexdigest())
            raw = json.dumps(packet).encode("utf-8")
            packet_file.write_bytes(raw)
            digest = hashlib.sha256(raw).hexdigest()
            for name in ("export-receipt.json", "qualification-review.json"):
                path = folder / name
                receipt = json.loads(path.read_text())
                receipt["qualification_sha256"] = digest
                if name == "export-receipt.json":
                    receipt["qualification_bytes"] = len(raw)
                path.write_text(json.dumps(receipt))
            for flags in ([], ["-O"]):
                with self.subTest(flags=flags):
                    result = subprocess.run([sys.executable, *flags, str(script)],
                                            capture_output=True, text=True, timeout=15)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertIn("command coverage", result.stderr)


    def test_object_parity_requires_exact_inventory_and_readback(self):
        for mutation in ("duplicate", "digest", "size"):
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                for name in (DIAGNOSTICS, AUDIT):
                    shutil.copytree(EVIDENCE / name, root / name)
                folder = root / DIAGNOSTICS
                packet_file = folder / "qualification.json"
                packet = json.loads(packet_file.read_bytes())
                record = next(r for r in packet["records"]
                              if r["path"] == "qualification-01/result.json")
                result = json.loads(record["text"])
                objects = result["default_objects_byte_identical"]
                if mutation == "duplicate":
                    objects[1] = dict(objects[0])
                elif mutation == "digest":
                    objects[1]["sha256"] = "0" * 64
                else:
                    objects[1]["bytes"] += 1
                raw = json.dumps(result).encode("utf-8")
                record.update(text=raw.decode(), bytes=len(raw),
                              sha256=hashlib.sha256(raw).hexdigest())
                raw = json.dumps(packet).encode("utf-8")
                packet_file.write_bytes(raw)
                digest = hashlib.sha256(raw).hexdigest()
                for name in ("export-receipt.json", "qualification-review.json"):
                    path = folder / name
                    receipt = json.loads(path.read_text())
                    receipt["qualification_sha256"] = digest
                    if name == "export-receipt.json":
                        receipt["qualification_bytes"] = len(raw)
                    path.write_text(json.dumps(receipt))
                for flags in ([], ["-O"]):
                    with self.subTest(mutation=mutation, flags=flags):
                        run = subprocess.run([sys.executable, *flags,
                                              str(folder / "verify_saved_evidence.py")],
                                             capture_output=True, text=True, timeout=15)
                        self.assertNotEqual(run.returncode, 0, run.stdout)
                        self.assertIn("object parity", run.stderr)


if __name__ == "__main__":
    unittest.main()
