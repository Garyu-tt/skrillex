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


class CoverageOutputAliasTests(unittest.TestCase):
    def test_output_refuses_input_aliases_but_check_is_read_only(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            support = root / "support.json"
            source = {"name": "intel-xed", "revision": "fixture"}
            catalog.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_state": "catalogued", "source": source, "forms": []}), encoding="utf-8")
            support.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_source": source, "forms": {}}), encoding="utf-8")
            original = {p: p.read_bytes() for p in (catalog, support)}
            args = ["--catalog", str(catalog), "--support", str(support), "--repo-root", str(ROOT)]
            rendered = b"fixture report\n"
            with patch.object(coverage, "render_summary", return_value=rendered.decode()):
                for source_path in original:
                    kinds = ["direct", "hardlink", "symlink"] if os.name != "nt" else ["direct"]
                    for kind in kinds:
                        with self.subTest(source=source_path.name, kind=kind):
                            alias = root / "alias.md"
                            if kind == "direct":
                                alias = source_path
                            elif kind == "hardlink":
                                os.link(source_path, alias)
                            else:
                                alias.symlink_to(source_path)
                            try:
                                stderr = io.StringIO()
                                with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                    self.assertEqual(coverage.main(args + ["--output", str(alias)]), 2)
                                self.assertIn("output must not alias", stderr.getvalue())
                                self.assertTrue(alias.samefile(source_path))
                                for path, data in original.items():
                                    self.assertEqual(path.read_bytes(), data)
                                stderr = io.StringIO()
                                with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                    self.assertEqual(coverage.main(args + ["--check", str(alias)]), 2)
                                self.assertIn("coverage summary is stale", stderr.getvalue())
                                for path, data in original.items():
                                    self.assertEqual(path.read_bytes(), data)
                            finally:
                                if kind != "direct":
                                    alias.unlink()
                blocked = root / "directory.md"
                blocked.mkdir()
                stderr = io.StringIO()
                with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                    self.assertEqual(coverage.main(args + ["--output", str(blocked)]), 2)
                self.assertTrue(blocked.is_dir())
                self.assertIn("error:", stderr.getvalue())
                output = root / "report.md"
                for _ in range(2):
                    with redirect_stdout(io.StringIO()):
                        self.assertEqual(coverage.main(args + ["--output", str(output)]), 0)
                        self.assertEqual(coverage.main(args + ["--check", str(output)]), 0)
                    self.assertEqual(output.read_bytes(), rendered)
                for path, data in original.items():
                    self.assertEqual(path.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
