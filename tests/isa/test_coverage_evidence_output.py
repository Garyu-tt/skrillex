# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa import coverage


class CoverageEvidenceOutputTests(unittest.TestCase):
    def test_output_preserves_validated_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            code = root / "implementation.c"
            test = root / "regression.py"
            code.write_bytes(b"implementation\n")
            test.write_bytes(b"regression\n")
            catalog, support = root / "catalog.json", root / "support.json"
            source = {"name": "intel-xed", "revision": "fixture"}
            catalog.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_state": "catalogued", "source": source,
                "forms": [{"id": "fixture", "state": "catalogued"}]}), encoding="utf-8")
            claim = {stage: {"state": "missing", "evidence": []} for stage in coverage.STAGES}
            claim["decode"] = {"state": "verified", "evidence": [
                "  code:implementation.c::decode  ", "test:regression.py::test_decode",
                "code:implementation.c", "command:regression.py"]}
            support.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_source": source, "forms": {"fixture": claim}}), encoding="utf-8")
            original = {p: p.read_bytes() for p in (code, test, catalog, support)}
            args = ["--catalog", str(catalog), "--support", str(support), "--repo-root", str(root)]
            with patch.object(coverage, "render_summary", return_value="fixture report\n"):
                for evidence in (code, test):
                    kinds = ["direct", "hardlink", "symlink"] if os.name != "nt" else ["direct"]
                    for kind in kinds:
                        with self.subTest(evidence=evidence.name, alias=kind):
                            alias = root / "alias.md" if kind != "direct" else evidence
                            if kind == "hardlink":
                                os.link(evidence, alias)
                            elif kind == "symlink":
                                alias.symlink_to(evidence)
                            try:
                                stderr = io.StringIO()
                                with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                    self.assertEqual(coverage.main(args + ["--output", str(alias)]), 2)
                                self.assertIn("output must not alias validated evidence", stderr.getvalue())
                                self.assertTrue(alias.samefile(evidence))
                                stderr = io.StringIO()
                                with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                    self.assertEqual(coverage.main(args + ["--check", str(alias)]), 2)
                                self.assertIn("coverage summary is stale", stderr.getvalue())
                                for path, data in original.items():
                                    self.assertEqual(path.read_bytes(), data)
                            finally:
                                if kind != "direct":
                                    alias.unlink()
                                evidence.write_bytes(original[evidence])
                output = root / "report.md"
                for _ in range(2):
                    with redirect_stdout(io.StringIO()):
                        self.assertEqual(coverage.main(args + ["--output", str(output)]), 0)
                        self.assertEqual(coverage.main(args + ["--check", str(output)]), 0)
                    self.assertEqual(output.read_bytes(), b"fixture report\n")
                for path, data in original.items():
                    self.assertEqual(path.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
