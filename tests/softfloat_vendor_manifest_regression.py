"""Reject ambiguous JSON vendor manifests even when last values are valid."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
CASES = (
    ("manifest.json", "verify_softfloat_vendor.py"),
    ("ext80-manifest.json", "verify_x87_softfloat_vendor.py"),
    ("sse-manifest.json", "verify_sse_softfloat_vendor.py"),
)


class ManifestRegression(unittest.TestCase):
    def test_vendor_manifests(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "tools").mkdir()
            (root / "third_party").mkdir()
            vendor = root / "third_party/bochs-softfloat3e"
            shutil.copytree(REPO / "third_party/bochs-softfloat3e", vendor)
            for script in (REPO / "tools").glob("*softfloat*vendor*.py"):
                shutil.copy2(script, root / "tools" / script.name)

            def invoke(script):
                return subprocess.run([sys.executable, "-B", "-O", str(root / "tools" / script)],
                                      capture_output=True, text=True, timeout=15)

            for filename, script in CASES:
                path = vendor / filename
                original = path.read_bytes()
                self.assertEqual(invoke(script).returncode, 0)
                manifest = json.loads(original)
                variants = [
                    '{"commit":"wrong",' + original.decode().lstrip()[1:],
                    json.dumps(manifest).replace('"path":', '"path":"wrong","path":', 1),
                    '{"extra":NaN,' + original.decode().lstrip()[1:],
                ]
                for variant in variants:
                    with self.subTest(filename=filename, variant=variant[:45]):
                        self.assertNotEqual(variant.encode(), original)
                        path.write_text(variant, encoding="utf-8")
                        result = invoke(script)
                        path.write_bytes(original)
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertIn("manifest", result.stderr.lower())


if __name__ == "__main__":
    unittest.main()
