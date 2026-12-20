"""Reject resealed gzip receipts with inconsistent historical tool identity."""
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

class GzipReceiptTests(unittest.TestCase):
    def test_resealed_gzip_contradictions(self):
        for field, value in (("gzip_binary", "/usr/bin/false"),
                             ("gzip_version", "unknown"),
                             ("stderr", "gzip: unexpected end of file"),
                             ("cpu_count", True),
                             ("cpu_count", 0)):
            with self.subTest(field=field, value=value), tempfile.TemporaryDirectory() as directory:
                repo = Path(directory)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    rel = Path(entry["path"])
                    (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / rel, repo / rel)
                relative = "raw/v1/independent-gzip.json"
                receipt = json.loads((packet / relative).read_bytes())
                receipt[field] = value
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
                self.assertIn("gzip receipt", result.stderr)

if __name__ == "__main__":
    unittest.main()
