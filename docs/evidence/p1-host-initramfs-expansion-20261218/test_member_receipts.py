"""Reject resealed contradictions in the historical initramfs member map."""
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


class MemberReceiptTests(unittest.TestCase):
    def test_resealed_incorrect_members_refused(self):
        def changed(rows, name):
            if name == "missing":
                rows.pop()
            elif name == "kind":
                rows[1]["kind"] = "cpio"
            elif name == "offset":
                rows[1]["source_offset"] += 1
            elif name == "boolean":
                rows[0]["source_offset"] = False
            elif name == "digest":
                rows[1]["decoded_sha256"] = "0" * 64
            elif name == "extent":
                rows[1]["output_bytes"] -= 1

        for version in (1, 2):
            for case in ("missing", "kind", "offset", "boolean", "digest", "extent"):
                with self.subTest(version=version, case=case), tempfile.TemporaryDirectory() as tmp:
                    repo = Path(tmp)
                    packet = repo / ROOT.relative_to(REPO)
                    shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
                    for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                        path = Path(entry["path"])
                        (repo / path).parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(REPO / path, repo / path)
                    rel = f"raw/v{version}/stock-output-01/manifest.json"
                    output = json.loads((packet / rel).read_bytes())
                    changed(output["members"], case)
                    data = json.dumps(output).encode()
                    (packet / rel).write_bytes(data)
                    manifest = packet / "MANIFEST.json"
                    inventory = json.loads(manifest.read_bytes())
                    row = next(x for x in inventory["files"] if x["path"] == rel)
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                    manifest.write_text(json.dumps(inventory), encoding="utf-8")
                    for flags in ([], ["-O"]):
                        result = subprocess.run(
                            [sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                            capture_output=True, timeout=10)
                        self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                        self.assertIn(b"member map", result.stderr)

    def test_resealed_output_provenance_refused(self):
        for version in (1, 2):
            for field, value in (
                ("max_output_bytes", 1),
                ("max_output_bytes", 134217728.0),
                ("source_path", "/other/initrd"),
                ("output_filename", "other.cpio"),
                ("source_identity", {"st_size": 19657493}),
            ):
                with self.subTest(version=version, field=field, value=value), tempfile.TemporaryDirectory() as tmp:
                    repo = Path(tmp)
                    packet = repo / ROOT.relative_to(REPO)
                    shutil.copytree(ROOT, packet, ignore=shutil.ignore_patterns("__pycache__"))
                    for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                        path = Path(entry["path"])
                        (repo / path).parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(REPO / path, repo / path)
                    rel = f"raw/v{version}/stock-output-01/manifest.json"
                    output = json.loads((packet / rel).read_bytes())
                    output[field] = value
                    data = json.dumps(output).encode()
                    (packet / rel).write_bytes(data)
                    manifest = packet / "MANIFEST.json"
                    inventory = json.loads(manifest.read_bytes())
                    row = next(x for x in inventory["files"] if x["path"] == rel)
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                    manifest.write_text(json.dumps(inventory), encoding="utf-8")
                    for flags in ([], ["-O"]):
                        result = subprocess.run(
                            [sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                            capture_output=True, timeout=10)
                        self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                        self.assertIn(b"output provenance", result.stderr)



if __name__ == "__main__":
    unittest.main()
