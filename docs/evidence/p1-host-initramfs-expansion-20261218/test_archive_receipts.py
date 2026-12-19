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


class ArchiveReceiptTests(unittest.TestCase):
    def test_resealed_archive_claims_are_not_evidence(self):
        for case in ("empty", "count", "size_type", "hash", "sequence", "schema"):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    target = repo / path
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, target)
                inventory = json.loads((packet / "MANIFEST.json").read_bytes())
                for version in (1, 2):
                    name = f"raw/v{version}/stock-output-01/manifest.json"
                    target = packet / name
                    receipt = json.loads(target.read_bytes())
                    if case == "empty":
                        receipt["cpio_archives"] = []
                    elif case == "count":
                        receipt["cpio_archives"][0]["entries_including_trailer"] = 1
                    elif case == "size_type":
                        receipt["cpio_archives"][0]["bytes"] = 11561688.0
                    elif case == "hash":
                        receipt["cpio_archives"][0]["sha256"] = "0" * 64
                    elif case == "sequence":
                        receipt["archive_sequence_sha256"] = "0" * 64
                    else:
                        receipt["schema"] = "unknown"
                    data = json.dumps(receipt).encode()
                    target.write_bytes(data)
                    row = next(x for x in inventory["files"] if x["path"] == name)
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                (packet / "MANIFEST.json").write_text(json.dumps(inventory), encoding="utf-8")
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=15)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertTrue(any(word in result.stderr for word in
                                        (b"CPIO archive", b"integer", b"receipt schema")),
                                    result.stderr.decode())


if __name__ == "__main__":
    unittest.main()
