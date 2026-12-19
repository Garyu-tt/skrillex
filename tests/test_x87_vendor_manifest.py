#!/usr/bin/env python3
"""Exercise the real vendor verifier with isolated manifest mutations."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class VendorManifestTests(unittest.TestCase):
    def test_reject_ambiguous_manifest(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "tools").mkdir()
            for name in ("verify_x87_softfloat_manifest.py", "verify_x87_softfloat_vendor.py", "verify_softfloat_vendor.py"):
                shutil.copy2(ROOT / "tools" / name, root / "tools" / name)
            shutil.copytree(ROOT / "third_party/bochs-softfloat3e",
                            root / "third_party/bochs-softfloat3e")
            manifest = root / "third_party/bochs-softfloat3e/ext80-manifest.json"
            original = manifest.read_text()
            document = json.loads(original)
            size = document["files"][0]["size"]
            mutations = {
                "duplicate-top-level-key": original.replace('"errors": []', '"errors": ["wrong"], "errors": []', 1),
                "duplicate-nested-key": original.replace(f'"size": {size}', f'"size": 0, "size": {size}', 1),
                "noninteger-size": original.replace(f'"size": {size}', f'"size": {size}.0', 1),
            }
            for flags in ([], ["-O"]):
                for label, content in [("original", original), *mutations.items()]:
                    with self.subTest(flags=flags, mutation=label):
                        manifest.write_text(content)
                        completed = subprocess.run([sys.executable, *flags, str(root / "tools/verify_x87_softfloat_manifest.py")],
                                                   capture_output=True, text=True, timeout=15)
                        self.assertEqual(completed.returncode == 0, label == "original", completed.stdout + completed.stderr)
                        if label != "original":
                            self.assertNotIn("extension: 28 byte-identical files", completed.stdout)


if __name__ == "__main__":
    unittest.main()
