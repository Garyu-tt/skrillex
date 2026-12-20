"""Historical unittest output must describe the expected passing controls."""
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

class ControlLogReceiptTests(unittest.TestCase):
    def test_resealed_false_pass_logs_refused(self):
        original = (ROOT / "raw/v2/controls.stderr").read_text()
        first, second = original.splitlines()[:2]
        cases = (
            original.replace(" ... ok", " ... FAIL", 1),
            original.replace(first, second, 1),
            original.replace("Ran 8 tests", "Not Ran 8 tests"),
            original.replace("\nOK\n", "\nFAILED\nOK\n"),
        )
        for log in cases:
            with self.subTest(log=log[:100]), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    (repo / path).parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, repo / path)
                manifest = packet / "MANIFEST.json"
                inventory = json.loads(manifest.read_bytes())
                def seal(rel, data):
                    (packet / rel).write_bytes(data)
                    row = next(x for x in inventory["files"] if x["path"] == rel)
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                data = log.encode()
                seal("raw/v2/controls.stderr", data)
                rel = "raw/v2/qualification.json"
                commands = json.loads((packet / rel).read_bytes())
                command = next(x for x in commands if x["name"] == "controls")
                command.update(stderr_bytes=len(data), stderr_sha256=hashlib.sha256(data).hexdigest())
                seal(rel, json.dumps(commands).encode())
                manifest.write_text(json.dumps(inventory))
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=10)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"control test report", result.stderr)

    def test_resealed_unexpected_diagnostics_refused(self):
        for version in (1, 2):
            for command, stream in (("controls", "stdout"), ("stock-expand", "stderr")):
                with self.subTest(version=version, command=command), tempfile.TemporaryDirectory() as tmp:
                    repo = Path(tmp)
                    packet = repo / ROOT.relative_to(REPO)
                    shutil.copytree(ROOT, packet)
                    for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                        path = Path(entry["path"])
                        (repo / path).parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(REPO / path, repo / path)
                    manifest = packet / "MANIFEST.json"
                    inventory = json.loads(manifest.read_bytes())
                    def seal(rel, data):
                        (packet / rel).write_bytes(data)
                        row = next(x for x in inventory["files"] if x["path"] == rel)
                        row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                    prefix = f"raw/v{version}"
                    data = b"ERROR: unexpected diagnostic\n"
                    seal(f"{prefix}/{command}.{stream}", data)
                    rel = f"{prefix}/qualification.json"
                    commands = json.loads((packet / rel).read_bytes())
                    row = next(x for x in commands if x["name"] == command)
                    row[stream + "_bytes"] = len(data)
                    row[stream + "_sha256"] = hashlib.sha256(data).hexdigest()
                    seal(rel, json.dumps(commands).encode())
                    manifest.write_text(json.dumps(inventory))
                    result = subprocess.run([sys.executable, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=10)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"unexpected diagnostic stream", result.stderr)

if __name__ == "__main__":
    unittest.main()
