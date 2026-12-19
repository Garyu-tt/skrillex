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


class CommandReceiptTests(unittest.TestCase):
    def test_resealed_wrong_commands_are_rejected(self):
        cases = (
            (1, "controls", ["true"]),
            (2, "controls", ["python3", "unrelated.py"]),
            (1, "stock-expand", ["python3", "unrelated.py"]),
            (2, "stock-expand", ["python3", "unrelated.py"]),
        )
        for version, name, argv in cases:
            with self.subTest(version=version, name=name), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    p = Path(entry["path"])
                    dst = repo / p
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / p, dst)
                rel = f"raw/v{version}/qualification.json"
                qualification = packet / rel
                commands = json.loads(qualification.read_bytes())
                next(x for x in commands if x["name"] == name)["argv"] = argv
                data = json.dumps(commands).encode()
                qualification.write_bytes(data)
                manifest = packet / "MANIFEST.json"
                inventory = json.loads(manifest.read_bytes())
                row = next(x for x in inventory["files"] if x["path"] == rel)
                row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                manifest.write_text(json.dumps(inventory), encoding="utf-8")
                result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")], capture_output=True)
                self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                self.assertIn(b"command identity", result.stderr)


if __name__ == "__main__":
    unittest.main()
