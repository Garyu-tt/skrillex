"""A mutated receipt must fail even when Python assertions are disabled."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]

class EvidenceVerifierTests(unittest.TestCase):
    def test_optimized_mode_rejects_tampered_artifact(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            packet = repo / ROOT.relative_to(REPO)
            shutil.copytree(ROOT, packet)
            for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                path = Path(entry["path"])
                dest = repo / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(REPO / path, dest)
            verifier = packet / "verify_saved_evidence.py"
            def invoke(flags):
                return subprocess.run([sys.executable, *flags, str(verifier)],
                                      capture_output=True, timeout=30)
            for flags in ([], ["-O"]):
                self.assertEqual(invoke(flags).returncode, 0)
            target = packet / "raw/v1/controls.stdout"
            target.write_bytes(target.read_bytes() + b"tampered")
            for flags in ([], ["-O"]):
                self.assertNotEqual(invoke(flags).returncode, 0)

if __name__ == "__main__":
    unittest.main()
