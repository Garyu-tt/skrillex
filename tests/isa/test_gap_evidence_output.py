# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix, main
from tools.isa.coverage import STAGES


class GapEvidenceOutputTests(unittest.TestCase):
    def test_output_preserves_local_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            code, test = root / "implementation.c", root / "regression.py"
            code.write_bytes(b"implementation\n")
            test.write_bytes(b"regression\n")
            source = {"name": "intel-xed", "revision": "fixture"}
            catalog = {"schema_version": 1, "architecture": "x86", "scope": "all",
                       "catalog_state": "catalogued", "source": source,
                       "forms": [{"id": "fixture", "state": "catalogued", "iclass": "ADD"}]}
            claim = {stage: {"state": "missing", "evidence": []} for stage in STAGES}
            claim["decode"] = {"state": "verified", "evidence": [
                "  code:implementation.c::decode  ", "test:regression.py::test_decode",
                "code:implementation.c", "command:regression.py"]}
            support = {"schema_version": 1, "architecture": "x86", "catalog_source": source,
                       "forms": {"fixture": claim}}
            catalog_path, support_path = root / "catalog.json", root / "support.json"
            catalog_path.write_text(json.dumps(catalog), encoding="utf-8")
            support_path.write_text(json.dumps(support), encoding="utf-8")
            original = {p: p.read_bytes() for p in (code, test, catalog_path, support_path)}
            args = ["--catalog", str(catalog_path), "--support", str(support_path),
                    "--repo-root", str(root), "--output"]
            expected = build_gap_matrix(catalog, support, root)
            for evidence in (code, test):
                kinds = ["direct", "hardlink", "symlink"] if os.name != "nt" else ["direct"]
                for kind in kinds:
                    with self.subTest(evidence=evidence.name, kind=kind):
                        alias = evidence if kind == "direct" else root / "alias.json"
                        if kind == "hardlink":
                            os.link(evidence, alias)
                        elif kind == "symlink":
                            alias.symlink_to(evidence)
                        try:
                            stderr = io.StringIO()
                            with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                self.assertEqual(main(args + [str(alias)]), 2)
                            self.assertIn("output must not alias validated evidence", stderr.getvalue())
                            self.assertTrue(alias.samefile(evidence))
                            for path, data in original.items():
                                self.assertEqual(path.read_bytes(), data)
                        finally:
                            if kind != "direct":
                                alias.unlink()
                            evidence.write_bytes(original[evidence])
            report = root / "report.json"
            for _ in range(2):
                with redirect_stdout(io.StringIO()):
                    self.assertEqual(main(args + [str(report)]), 0)
                self.assertEqual(json.loads(report.read_text(encoding="utf-8")), expected)
            for path, data in original.items():
                self.assertEqual(path.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
