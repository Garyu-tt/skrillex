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


class IndependentReviewReceiptTests(unittest.TestCase):
    def test_resealed_review_does_not_override_receipts(self):
        for case in ("schema", "before", "after", "missing", "size_type", "digest", "result", "reviewer", "reviewed", "execution", "limits", "format_source", "extra_claim", "markdown"):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    target = repo / path
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, target)
                name = "independent/review.json"
                target = packet / name
                review = json.loads(target.read_bytes())
                if case == "schema":
                    review["schema"] = "unknown"
                elif case == "before":
                    review["source_before_sha256"] = "0" * 64
                elif case == "after":
                    review["source_after_sha256"] = "0" * 64
                elif case == "missing":
                    del review["receipts"]["fifo-negative.json"]
                elif case == "size_type":
                    row = review["receipts"]["fifo-negative.json"]
                    row["bytes"] = float(row["bytes"])
                elif case == "digest":
                    review["receipts"]["fifo-corrected.json"]["sha256"] = "0" * 64
                elif case == "reviewer":
                    review["reviewer"] = "unrelated actor"
                elif case == "reviewed":
                    review["reviewed"].append("Physical boot qualified")
                elif case == "execution":
                    review["independent_execution"] = ["Ubuntu KDE on Switch verified"]
                elif case == "limits":
                    review["scope_limits"] = []
                elif case == "format_source":
                    review["primary_format_source"] = "https://example.invalid/"
                elif case == "extra_claim":
                    review["physical_execution"] = True
                elif case == "markdown":
                    name = "independent/REVIEW.md"
                    target = packet / name
                else:
                    review["result"] = "PASS physical boot"
                data = (target.read_bytes() + b"\nPhysical Switch boot verified.\n"
                        if case == "markdown" else json.dumps(review).encode())
                target.write_bytes(data)
                inventory = json.loads((packet / "MANIFEST.json").read_bytes())
                row = next(x for x in inventory["files"] if x["path"] == name)
                row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                (packet / "MANIFEST.json").write_text(json.dumps(inventory), encoding="utf-8")
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=15)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertTrue(b"independent review" in result.stderr or b"integer" in result.stderr,
                                    result.stderr.decode())


if __name__ == "__main__":
    unittest.main()
