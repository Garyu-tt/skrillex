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


    def test_both_report_writers_refuse_nonregular_outputs(self):
        import stat
        import subprocess

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, support = root / "catalog.json", root / "support.json"
            source = {"name": "intel-xed", "revision": "fixture", "license": "Apache-2.0"}
            statistics = dict.fromkeys(("source_files", "parsed_records", "catalogued_forms",
                "unique_iclasses", "forms_with_iform", "forms_without_iform",
                "forms_with_repeated_patterns"), 0)
            statistics["extensions"] = {}
            catalog.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_state": "catalogued", "scope": "all", "source": source,
                "statistics": statistics, "forms": []}), encoding="utf-8")
            support.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_source": source, "forms": {}}), encoding="utf-8")
            original = {p: p.read_bytes() for p in (catalog, support)}
            target_dir = root / "directory"
            target_dir.mkdir()
            marker = target_dir / "marker"
            marker.write_bytes(b"preserve")
            targets = [target_dir]
            if hasattr(os, "mkfifo"):
                fifo = root / "fifo"
                os.mkfifo(fifo)
                targets.append(fifo)
            if os.name != "nt":
                missing = root / "missing"
                dangling = root / "dangling"
                dangling.symlink_to(missing)
                loop = root / "loop"
                loop.symlink_to(loop)
                targets.extend([dangling, loop])
            for tool in ("gaps.py", "coverage.py"):
                args = [sys.executable, str(ROOT / "tools/isa" / tool),
                        "--catalog", str(catalog), "--support", str(support),
                        "--repo-root", str(root)]
                for path in targets:
                    with self.subTest(tool=tool, path=path.name):
                        result = subprocess.run(args + ["--output", str(path)],
                                                capture_output=True, timeout=15)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertIn(b"output must be a regular file", result.stderr)
                        if tool == "coverage.py":
                            result = subprocess.run(args + ["--check", str(path)],
                                                    capture_output=True, timeout=15)
                            self.assertEqual(result.returncode, 2, result.stderr)
                            self.assertIn(b"coverage summary is stale", result.stderr)
                output = root / (tool + ".report")
                result = subprocess.run(args + ["--output", str(output)],
                                        capture_output=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stderr)
                expected = output.read_bytes()
                self.assertTrue(expected)
                output.write_bytes(b"stale")
                result = subprocess.run(args + ["--output", str(output)],
                                        capture_output=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(output.read_bytes(), expected)
                if tool == "coverage.py":
                    result = subprocess.run(args + ["--check", str(output)],
                                            capture_output=True, timeout=15)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(output.read_bytes(), expected)
                for path, data in original.items():
                    self.assertEqual(path.read_bytes(), data)
            self.assertEqual(marker.read_bytes(), b"preserve")
            if hasattr(os, "mkfifo"):
                self.assertTrue(stat.S_ISFIFO(fifo.stat().st_mode))
            if os.name != "nt":
                self.assertTrue(dangling.is_symlink())
                self.assertFalse(missing.exists())
                self.assertTrue(loop.is_symlink())


if __name__ == "__main__":
    unittest.main()
