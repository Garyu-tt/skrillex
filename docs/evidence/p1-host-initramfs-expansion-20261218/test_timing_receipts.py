"""Reject resealed command receipts with invalid timing or ordering."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]

class TimingReceiptTests(unittest.TestCase):
    def test_resealed_timing_contradictions(self):
        for field, value in (("seconds", -1), ("seconds", True),
                             ("seconds", 0), ("started_utc", "not a date"),
                             ("started_utc", "2026-12-18T16:00:00+00:00"),
                             ("started_utc", "2026-12-18T16:37:17.512171")):
            with self.subTest(field=field, value=value), tempfile.TemporaryDirectory() as directory:
                repo = Path(directory)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    rel = Path(entry["path"])
                    (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / rel, repo / rel)
                relative = "raw/v2/qualification.json"
                receipt = json.loads((packet / relative).read_bytes())
                receipt[1][field] = value
                data = json.dumps(receipt).encode()
                (packet / relative).write_bytes(data)
                manifest = json.loads((packet / "MANIFEST.json").read_bytes())
                for entry in manifest["files"]:
                    if entry["path"] == relative:
                        entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                (packet / "MANIFEST.json").write_bytes(json.dumps(manifest).encode())
                result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")],
                                        capture_output=True, text=True, timeout=20)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("command timing", result.stderr)

    def test_control_duration_cannot_be_shorter_than_test_report(self):
        for version in (1, 2):
            with self.subTest(version=version), tempfile.TemporaryDirectory() as directory:
                repo = Path(directory)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    rel = Path(entry["path"])
                    (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / rel, repo / rel)
                relative = f"raw/v{version}/qualification.json"
                receipt = json.loads((packet / relative).read_bytes())
                next(row for row in receipt if row["name"] == "controls")["seconds"] = 0.001
                data = json.dumps(receipt).encode()
                (packet / relative).write_bytes(data)
                manifest = json.loads((packet / "MANIFEST.json").read_bytes())
                for entry in manifest["files"]:
                    if entry["path"] == relative:
                        entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                (packet / "MANIFEST.json").write_bytes(json.dumps(manifest).encode())
                result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")],
                                        capture_output=True, text=True, timeout=20)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("control duration", result.stderr)

    def test_corrected_run_cannot_precede_original_run(self):
        with tempfile.TemporaryDirectory() as directory:
            repo = Path(directory)
            packet = repo / ROOT.relative_to(REPO)
            shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
            for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                rel = Path(entry["path"])
                (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(REPO / rel, repo / rel)
            relative = "raw/v2/qualification.json"
            receipt = json.loads((packet / relative).read_bytes())
            for row in receipt:
                row["started_utc"] = row["started_utc"].replace("16:37:", "16:31:")
            data = json.dumps(receipt).encode()
            (packet / relative).write_bytes(data)
            manifest = json.loads((packet / "MANIFEST.json").read_bytes())
            for entry in manifest["files"]:
                if entry["path"] == relative:
                    entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            (packet / "MANIFEST.json").write_bytes(json.dumps(manifest).encode())
            result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")],
                                    capture_output=True, text=True, timeout=20)
            self.assertNotEqual(result.returncode, 0, result.stdout)
            self.assertIn("version chronology", result.stderr)

if __name__ == "__main__":
    unittest.main()
