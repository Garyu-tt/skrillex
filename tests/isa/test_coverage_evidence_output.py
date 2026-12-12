# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import contextmanager, redirect_stderr, redirect_stdout
import io
import json
import os
import stat
import subprocess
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


    def test_output_refuses_special_files_without_touching_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, support = root / "catalog.json", root / "support.json"
            source = {"name": "intel-xed", "revision": "fixture", "license": "fixture"}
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
            args = [sys.executable, str(ROOT / "tools/isa/coverage.py"),
                    "--catalog", str(catalog), "--support", str(support),
                    "--repo-root", str(root)]
            target_dir = root / "directory"
            target_dir.mkdir()
            marker = target_dir / "marker"
            marker.write_bytes(b"keep")
            paths = [target_dir]
            if hasattr(os, "mkfifo"):
                fifo = root / "fifo"
                os.mkfifo(fifo)
                paths.append(fifo)
            if os.name != "nt":
                missing = root / "missing"
                dangling = root / "dangling"
                dangling.symlink_to(missing)
                paths.append(dangling)
            for path in paths:
                with self.subTest(path=path.name):
                    for mode, diagnostic in (("--output", b"output must be a regular file"),
                                             ("--check", b"coverage summary is stale")):
                        result = subprocess.run(args + [mode, str(path)],
                                                capture_output=True, timeout=15)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertIn(diagnostic, result.stderr)
            self.assertEqual(marker.read_bytes(), b"keep")
            if hasattr(os, "mkfifo"):
                self.assertTrue(stat.S_ISFIFO(fifo.stat().st_mode))
            if os.name != "nt":
                self.assertTrue(dangling.is_symlink())
                self.assertFalse(missing.exists())
            report = root / "report.md"
            destinations = [report, report]
            if os.name != "nt":
                alias = root / "alias.md"
                alias.symlink_to(report)
                destinations.append(alias)
            for path in destinations:
                for mode in ("--output", "--check"):
                    result = subprocess.run(args + [mode, str(path)],
                                            capture_output=True, timeout=15)
                    self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(report.read_bytes())
            for path, data in original.items():
                self.assertEqual(path.read_bytes(), data)


    def test_atomic_publication_preserves_previous_report_on_replace_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, support = root / "catalog.json", root / "support.json"
            source = {"name": "intel-xed", "revision": "fixture"}
            catalog.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_state": "catalogued", "source": source, "forms": []}), encoding="utf-8")
            support.write_text(json.dumps({"schema_version": 1, "architecture": "x86",
                "catalog_source": source, "forms": {}}), encoding="utf-8")
            original = {p: p.read_bytes() for p in (catalog, support)}
            args = ["--catalog", str(catalog), "--support", str(support), "--repo-root", str(root)]
            rendered = b"fixture report\n"
            for kind in (["fresh", "existing", "symlink"] if os.name != "nt" else ["fresh", "existing"]):
                with self.subTest(kind=kind):
                    report = root / (kind + ".md")
                    target = report
                    if kind != "fresh":
                        report.write_bytes(b"previous report\n")
                    if kind == "symlink":
                        target = root / "alias.md"
                        target.symlink_to(report)
                    before = set(root.iterdir())
                    def fail_replace(staged, destination):
                        self.assertEqual(Path(staged).read_bytes(), rendered)
                        self.assertEqual(Path(destination).resolve(), report.resolve())
                        raise OSError("injected replace failure")
                    with patch.object(coverage, "render_summary", return_value=rendered.decode()):
                        stderr = io.StringIO()
                        with patch.object(coverage.os, "replace", side_effect=fail_replace) as replace:
                            with redirect_stdout(io.StringIO()) as stdout, redirect_stderr(stderr):
                                self.assertEqual(coverage.main(args + ["--output", str(target)]), 2)
                            replace.assert_called_once()
                        self.assertIn("injected replace failure", stderr.getvalue())
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertEqual(set(root.iterdir()), before)
                        if kind == "fresh":
                            self.assertFalse(report.exists())
                        else:
                            self.assertEqual(report.read_bytes(), b"previous report\n")
                        if kind == "symlink":
                            self.assertTrue(target.is_symlink())
                        original_tempfile = coverage.tempfile.NamedTemporaryFile
                        @contextmanager
                        def short_tempfile(*args, **kwargs):
                            with original_tempfile(*args, **kwargs) as stream:
                                real_write = stream.write
                                with patch.object(stream, "write", side_effect=lambda data: real_write(data[:1])):
                                    yield stream
                        stderr = io.StringIO()
                        with patch.object(coverage.tempfile, "NamedTemporaryFile", side_effect=short_tempfile), \
                             patch.object(coverage.os, "replace") as replace:
                            with redirect_stdout(io.StringIO()) as stdout, redirect_stderr(stderr):
                                self.assertEqual(coverage.main(args + ["--output", str(target)]), 2)
                            replace.assert_not_called()
                        self.assertIn("short coverage summary write", stderr.getvalue())
                        self.assertEqual(stdout.getvalue(), "")
                        self.assertEqual(set(root.iterdir()), before)
                        if kind == "fresh":
                            self.assertFalse(report.exists())
                        else:
                            self.assertEqual(report.read_bytes(), b"previous report\n")
                        if kind == "symlink":
                            self.assertTrue(target.is_symlink())
                        with redirect_stdout(io.StringIO()):
                            self.assertEqual(coverage.main(args + ["--output", str(target)]), 0)
                            self.assertEqual(coverage.main(args + ["--check", str(target)]), 0)
                        self.assertEqual(report.read_bytes(), rendered)
                        self.assertFalse(list(root.glob(".coverage-*")))
                        if kind == "symlink":
                            self.assertTrue(target.is_symlink())
                        for path, data in original.items():
                            self.assertEqual(path.read_bytes(), data)

if __name__ == "__main__":
    unittest.main()
