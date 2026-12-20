"""Reject resealed FIFO receipts inconsistent with the recorded experiment."""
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

class FifoReceiptTests(unittest.TestCase):
    def test_resealed_fifo_contradictions(self):
        cases = [
            ("fifo-negative.json", "timeout_seconds", True),
            ("fifo-negative.json", "elapsed_seconds", 0.01),
            ("fifo-negative.json", "stderr", "unrelated error"),
            ("fifo-corrected.json", "elapsed_seconds", 3.0),
            ("fifo-corrected.json", "stderr", "unrelated error"),
            ("fifo-corrected.json", "argv", ["python3", "-V"]),
        ]
        for filename, field, value in cases:
            with self.subTest(filename=filename, field=field), tempfile.TemporaryDirectory() as directory:
                repo = Path(directory)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    rel = Path(entry["path"])
                    (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / rel, repo / rel)
                def write(path, value):
                    data = json.dumps(value).encode()
                    path.write_bytes(data)
                    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
                relative = "independent/" + filename
                receipt = json.loads((packet / relative).read_bytes())
                receipt[field] = value
                seal = write(packet / relative, receipt)
                review = json.loads((packet / "independent/review.json").read_bytes())
                review["receipts"][filename] = seal
                review_seal = write(packet / "independent/review.json", review)
                manifest = json.loads((packet / "MANIFEST.json").read_bytes())
                for entry in manifest["files"]:
                    if entry["path"] == relative:
                        entry.update(seal)
                    elif entry["path"] == "independent/review.json":
                        entry.update(review_seal)
                write(packet / "MANIFEST.json", manifest)
                result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")],
                                        capture_output=True, text=True, timeout=20)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertIn("FIFO receipt", result.stderr)

if __name__ == "__main__":
    unittest.main()
