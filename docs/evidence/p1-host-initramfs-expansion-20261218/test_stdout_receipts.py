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

class StdoutReceiptTests(unittest.TestCase):
    def test_resealed_stdout_must_match_output_manifest(self):
        for field, bad in (("output_bytes", 1), ("saved_output_verified", False), ("gzip_members", True)):
            with self.subTest(field=field), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    p = Path(entry["path"])
                    dst = repo / p
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / p, dst)
                name = "raw/v2/stock-expand.stdout"
                target = packet / name
                obj = json.loads(target.read_bytes())
                obj[field] = bad
                data = json.dumps(obj).encode()
                target.write_bytes(data)
                qualification = packet / "raw/v2/qualification.json"
                commands = json.loads(qualification.read_bytes())
                command = next(x for x in commands if x["name"] == "stock-expand")
                command.update(stdout_bytes=len(data), stdout_sha256=hashlib.sha256(data).hexdigest())
                qualification.write_text(json.dumps(commands), encoding="utf-8")
                manifest = packet / "MANIFEST.json"
                inventory = json.loads(manifest.read_bytes())
                for rel in (name, "raw/v2/qualification.json"):
                    b = (packet / rel).read_bytes()
                    row = next(x for x in inventory["files"] if x["path"] == rel)
                    row.update(bytes=len(b), sha256=hashlib.sha256(b).hexdigest())
                manifest.write_text(json.dumps(inventory), encoding="utf-8")
                result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")], capture_output=True)
                self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                self.assertIn(b"stdout receipt", result.stderr)

if __name__ == "__main__":
    unittest.main()
