# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
import tempfile
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa.gaps import build_gap_matrix, main
from tools.isa.xed_model import XedFormatError


class GapMatrixTests(unittest.TestCase):
    def setUp(self):
        self.source = {"name": "intel-xed", "revision": "fixture"}
        self.catalog = {"schema_version": 1, "architecture": "x86",
                        "catalog_state": "catalogued", "scope": "all", "source": self.source,
                        "forms": [
                            {"id": "b", "state": "catalogued", "iclass": "ADD",
                             "extension": "BASE", "category": "BINARY", "patterns": ["b"]},
                            {"id": "a", "state": "catalogued", "iclass": "ADD",
                             "extension": "BASE", "category": "BINARY", "patterns": ["a"]},
                            {"id": "c", "state": "catalogued", "iclass": "VADDPS",
                             "extension": "AVX", "category": "SIMD"}]}
        missing = {"state": "missing", "evidence": []}
        partial = {"state": "partial", "evidence": ["code:tools/isa/gaps.py"]}
        excluded = {"state": "unsupported_by_design", "evidence": [], "rationale": "fixture"}
        self.support = {"schema_version": 1, "architecture": "x86", "catalog_source": self.source,
                        "forms": {"a": {"decode": partial, "semantics": missing,
                                        "translation": excluded, "verification": missing}}}

    def test_keeps_unclaimed_forms_and_exact_stage_states(self):
        report = build_gap_matrix(self.catalog, self.support, ROOT)
        rows = {row["id"]: row for row in report["forms"]}
        self.assertEqual(set(rows), {"a", "b", "c"})
        self.assertEqual(rows["a"]["stages"]["decode"]["state"], "partial")
        self.assertEqual(rows["b"]["stages"]["decode"]["state"], "missing")
        self.assertEqual(rows["a"]["patterns"], ["a"])
        self.assertEqual(rows["a"]["excluded_stages"], ["translation"])
        self.assertNotIn("translation", rows["a"]["work_stages"])
        self.assertIn("translation", rows["b"]["work_stages"])
        self.assertEqual(report["stage_counts"]["decode"]["missing"], 2)
        self.assertEqual(report["stage_counts"]["decode"]["partial"], 1)
        self.assertEqual(report["stage_counts"]["decode"]["verified"], 0)
        self.assertEqual(sum(g["entries"] for g in report["families"]), 3)

    def test_deterministic_order_and_no_unknown_ids(self):
        expected = build_gap_matrix(self.catalog, self.support, ROOT)
        self.catalog["forms"].reverse()
        self.assertEqual(expected, build_gap_matrix(self.catalog, self.support, ROOT))
        self.support["forms"]["unknown"] = {}
        with self.assertRaisesRegex(XedFormatError, "unknown form IDs"):
            build_gap_matrix(self.catalog, self.support, ROOT)

    def test_cli_refuses_input_aliases_and_preserves_both_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            support = root / "support.json"
            catalog.write_text(json.dumps(self.catalog), encoding="utf-8")
            support.write_text(json.dumps(self.support), encoding="utf-8")
            original = {p: p.read_bytes() for p in (catalog, support)}
            args = ["--catalog", str(catalog), "--support", str(support),
                    "--repo-root", str(ROOT)]
            for source in (catalog, support):
                kinds = ["direct", "hardlink", "symlink"] if os.name != "nt" else ["direct"]
                for kind in kinds:
                    with self.subTest(source=source.name, kind=kind):
                        alias = root / "alias.json"
                        if kind == "direct":
                            alias = source
                        elif kind == "hardlink":
                            os.link(source, alias)
                        else:
                            alias.symlink_to(source)
                        stderr = io.StringIO()
                        try:
                            with redirect_stdout(io.StringIO()), redirect_stderr(stderr):
                                self.assertEqual(main(args + ["--output", str(alias)]), 2)
                            self.assertIn("output must not alias", stderr.getvalue())
                            for path, data in original.items():
                                self.assertEqual(path.read_bytes(), data)
                        finally:
                            if kind != "direct":
                                alias.unlink()
            output = root / "report.json"
            for _ in range(2):
                with redirect_stdout(io.StringIO()):
                    self.assertEqual(main(args + ["--output", str(output)]), 0)
                self.assertEqual(json.loads(output.read_text(encoding="utf-8")),
                                 build_gap_matrix(self.catalog, self.support, ROOT))
            for path, data in original.items():
                self.assertEqual(path.read_bytes(), data)


    @unittest.skipUnless(hasattr(os, "mkfifo") and os.name != "nt", "POSIX FIFO and symlink test")
    def test_cli_refuses_nonregular_output_without_blocking(self):
        import subprocess
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog = root / "catalog.json"
            support = root / "support.json"
            catalog.write_text(json.dumps(self.catalog), encoding="utf-8")
            support.write_text(json.dumps(self.support), encoding="utf-8")
            original = {p: p.read_bytes() for p in (catalog, support)}
            fifo = root / "pipe"
            os.mkfifo(fifo)
            linked_fifo = root / "linked-pipe"
            linked_fifo.symlink_to(fifo)
            missing = root / "missing"
            dangling = root / "dangling"
            dangling.symlink_to(missing)
            blocked = root / "directory"
            blocked.mkdir()
            outputs = (fifo, linked_fifo, dangling, blocked)
            identities = {p: p.lstat() for p in outputs}
            args = [sys.executable, "-m", "tools.isa.gaps",
                    "--catalog", str(catalog), "--support", str(support),
                    "--repo-root", str(ROOT), "--output"]
            for output in outputs:
                with self.subTest(output=output.name):
                    result = subprocess.run(args + [str(output)], cwd=ROOT,
                                            capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn("output must be a regular file", result.stderr)
                    current = output.lstat()
                    self.assertEqual((current.st_dev, current.st_ino, current.st_mode),
                                     (identities[output].st_dev, identities[output].st_ino,
                                      identities[output].st_mode))
                    self.assertFalse(missing.exists())
                    for path, data in original.items():
                        self.assertEqual(path.read_bytes(), data)
            report = root / "report.json"
            for _ in range(2):
                result = subprocess.run(args + [str(report)], cwd=ROOT,
                                        capture_output=True, text=True, timeout=10)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(json.loads(report.read_text(encoding="utf-8")),
                                 build_gap_matrix(self.catalog, self.support, ROOT))


if __name__ == "__main__":
    unittest.main()
