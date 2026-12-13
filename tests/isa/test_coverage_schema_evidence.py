# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise schema and evidence validation together on a synthetic overlay."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.coverage import STAGES, validate_support
from tools.isa.xed_model import XedFormatError


class SchemaEvidenceTests(unittest.TestCase):
    def test_schema_and_evidence(self):
        with TemporaryDirectory() as td:
            root = Path(td).resolve()
            evidence = root / "test.py"
            evidence.write_text("pass\n", encoding="utf-8")
            source = {"name": "intel-xed", "revision": "fixture"}
            catalog = {"schema_version": 1, "architecture": "x86",
                       "catalog_state": "catalogued", "source": source,
                       "forms": [{"id": "xed:fixture", "state": "catalogued"}]}
            support = {"schema_version": 1, "architecture": "x86",
                       "catalog_source": source, "forms": {"xed:fixture": {
                           stage: {"state": "missing", "evidence": []} for stage in STAGES}}}
            decode = {"state": "verified", "evidence": ["test:test.py"]}
            support["forms"]["xed:fixture"]["decode"] = decode
            seen = set()
            counts = validate_support(catalog, support, root, local_paths=seen)
            self.assertEqual(counts["decode"]["verified"], 1)
            self.assertEqual(seen, {evidence})
            for doc in ("catalog", "support"):
                for bad in (True, False, 1.0, 0, 2, "1", None, [], {}):
                    with self.subTest(doc=doc, bad=bad), self.assertRaisesRegex(
                            XedFormatError, "schema version 1"):
                        validate_support(
                            {**catalog, "schema_version": bad} if doc == "catalog" else catalog,
                            {**support, "schema_version": bad} if doc == "support" else support,
                            root)
            for bad in ("hardware:", "hardware:  ", "test:missing.py", "test:../outside.py"):
                with self.subTest(evidence=bad), self.assertRaises(XedFormatError):
                    decode["evidence"] = [bad]
                    validate_support(catalog, support, root)


if __name__ == "__main__":
    unittest.main()
