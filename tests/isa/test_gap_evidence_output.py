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

from tools.isa import gaps


class GapEvidenceOutputTests(unittest.TestCase):
    def test_output_preserves_catalog_overlay_and_local_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            code = root / "implementation.c"
            test = root / "regression.py"
            code.write_bytes(b"implementation\n")
            test.write_bytes(b"regression\n")
            catalog, support = root / "catalog.json", root / "support.json"
            source = {"name": "intel-xed", "revision": "fixture"}
            catalog_data = {"schema_version": 1, "architecture": "x86",
                "catalog_state": "catalogued", "scope": "all", "source": source,
                "forms": [{"id": "fixture", "iclass": "ADD", "state": "catalogued"}]}
            claim = {stage: {"state": "missing", "evidence": []} for stage in gaps.STAGES}
            claim["decode"] = {"state": "verified", "evidence": [
                "  code:implementation.c::decode  ", "test:regression.py::test_decode",
                "code:implementation.c", "command:regression.py"]}
            support_data = {"schema_version": 1, "architecture": "x86",
                "catalog_source": source, "forms": {"fixture": claim}}
            catalog.write_text(json.dumps(catalog_data), encoding="utf-8")
            support.write_text(json.dumps(support_data), encoding="utf-8")
            original = {p: p.read_bytes() for p in (code, test, catalog, support)}
            args = ["--catalog", str(catalog), "--support", str(support), "--repo-root", str(root)]
            for protected in original:
                kinds = ["direct", "hardlink", "symlink"] if os.name != "nt" else ["direct"]
                for kind in kinds:
                    with self.subTest(protected=protected.name, alias=kind):
                        alias = root / "alias.json" if kind != "direct" else protected
                        if kind == "hardlink":
                            os.link(protected, alias)
                        elif kind == "symlink":
                            alias.symlink_to(protected)
                        try:
                            stderr = io.StringIO()
                            with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                self.assertEqual(gaps.main(args + ["--output", str(alias)]), 2)
                            self.assertIn("output must not alias", stderr.getvalue())
                            self.assertTrue(alias.samefile(protected))
                            for path, data in original.items():
                                self.assertEqual(path.read_bytes(), data)
                        finally:
                            if kind != "direct":
                                alias.unlink()
                            protected.write_bytes(original[protected])
            output = root / "report.json"
            expected = gaps.build_gap_matrix(catalog_data, support_data, root)
            for _ in range(2):
                with redirect_stdout(io.StringIO()):
                    self.assertEqual(gaps.main(args + ["--output", str(output)]), 0)
                self.assertEqual(json.loads(output.read_text(encoding="utf-8")), expected)
            for path, data in original.items():
                self.assertEqual(path.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
