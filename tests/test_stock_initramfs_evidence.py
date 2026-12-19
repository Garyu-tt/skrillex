"""Regression controls for the sealed stock-initramfs evidence verifier."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
REL = Path("docs/evidence/p1-host-initramfs-expansion-20261218")


class EvidenceJSONTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = Path(tmp.name)
        self.root = self.repo / REL
        shutil.copytree(REPO / REL, self.root)
        for name in ("tools/linux/prepare_stock_initramfs.py", "tests/test_stock_initramfs.py"):
            target = self.repo / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(REPO / name, target)

    def verify(self, accepted):
        for flags in ([], ["-O"]):
            with self.subTest(flags=flags):
                result = subprocess.run(
                    [sys.executable, *flags, str(self.root / "verify_saved_evidence.py")],
                    capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode == 0, accepted,
                                 result.stdout + result.stderr)

    def replace_sealed(self, name, text):
        data = text.encode("utf-8")
        (self.root / name).write_bytes(data)
        p = self.root / "MANIFEST.json"
        manifest = json.loads(p.read_text())
        for item in manifest["files"]:
            if item["path"] == name:
                item.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                break
        else:
            self.fail("test fixture not in manifest")
        p.write_text(json.dumps(manifest))

    def test_original_evidence(self):
        self.verify(True)

    def test_duplicate_manifest_key(self):
        p = self.root / "MANIFEST.json"
        text = p.read_text()
        p.write_text(text.replace("{", '{"schema":"invalid",', 1))
        self.verify(False)

    def test_duplicate_sealed_receipt_key(self):
        name = "raw/v2/stock-output-01/manifest.json"
        text = (self.root / name).read_text()
        self.replace_sealed(name, text.replace("{", '{"saved_output_verified":false,', 1))
        self.verify(False)

    def test_truthy_nonboolean_receipt(self):
        name = "raw/v2/stock-output-01/manifest.json"
        receipt = json.loads((self.root / name).read_text())
        receipt["saved_output_verified"] = "false"
        self.replace_sealed(name, json.dumps(receipt))
        self.verify(False)

    def test_falsey_nonboolean_receipt(self):
        name = "raw/v2/stock-output-01/manifest.json"
        receipt = json.loads((self.root / name).read_text())
        receipt["physical_execution"] = 0
        self.replace_sealed(name, json.dumps(receipt))
        self.verify(False)

    def test_nonfinite_json(self):
        p = self.root / "MANIFEST.json"
        text = p.read_text()
        p.write_text(text.replace("{", '{"unused":1e999,', 1))
        self.verify(False)


if __name__ == "__main__":
    unittest.main()
