# SPDX-License-Identifier: GPL-3.0-or-later
"""The proposal CLI must not replace its own source graph."""
import contextlib
from io import StringIO
import json
from pathlib import Path
import tempfile
import unittest

from tools.superopt.bitwise import GRAPH_FORMAT, main, read_json, verify_record


class BitwisePathTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source = self.root / "graph.json"
        self.source.write_text(json.dumps({
            "format": GRAPH_FORMAT, "inputs": [],
            "nodes": [["CONST", "ones"], ["CONST", "zero"], ["IXOR", 0, 1]],
            "output": 2,
        }), encoding="utf-8")
        self.original = self.source.read_bytes()

    def propose(self, source, output):
        stdout, stderr = StringIO(), StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = main(["propose", str(source), "--out", str(output)])
        return code, stdout.getvalue(), stderr.getvalue()

    def assert_alias_refused(self, source, output):
        before = set(self.root.iterdir())
        code, stdout, stderr = self.propose(source, output)
        self.assertEqual(code, 1)
        self.assertEqual(stdout, "")
        self.assertIn("output aliases source graph", stderr)
        self.assertEqual(self.source.read_bytes(), self.original)
        self.assertEqual(set(self.root.iterdir()), before)

    def test_exact_and_normalized_source_alias(self):
        subdir = self.root / "subdir"
        subdir.mkdir()
        for output in (self.source, subdir / ".." / self.source.name):
            with self.subTest(output=output):
                self.assert_alias_refused(self.source, output)

    def test_symbolic_alias_in_both_directions_and_parent(self):
        alias = self.root / "alias.json"
        parent_alias = self.root / "parent-alias"
        try:
            alias.symlink_to(self.source)
            parent_alias.symlink_to(self.root, target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"symlinks unavailable: {error}")
        for source, output in ((self.source, alias), (alias, self.source),
                               (self.source, parent_alias / self.source.name)):
            with self.subTest(source=source, output=output):
                self.assert_alias_refused(source, output)
                self.assertTrue(alias.is_symlink())
                self.assertEqual(alias.read_bytes(), self.original)

    def test_hardlink_alias_in_both_directions(self):
        alias = self.root / "alias.json"
        try:
            alias.hardlink_to(self.source)
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"hardlinks unavailable: {error}")
        for source, output in ((self.source, alias), (alias, self.source)):
            with self.subTest(source=source, output=output):
                self.assert_alias_refused(source, output)
                self.assertTrue(alias.samefile(self.source))

    def test_distinct_existing_and_missing_output(self):
        output = self.root / "proof.json"
        for existing in (False, True):
            with self.subTest(existing=existing):
                if existing:
                    output.write_text("old output", encoding="utf-8")
                code, stdout, stderr = self.propose(self.source, output)
                self.assertEqual(code, 0)
                self.assertIn("verified", stdout)
                self.assertEqual(stderr, "")
                self.assertEqual(self.source.read_bytes(), self.original)
                self.assertEqual(verify_record(read_json(output))["proof"], {
                    "truth_table": 1, "rows": 1,
                    "before_instructions": 1, "after_instructions": 0,
                })
                self.assertEqual(set(self.root.iterdir()), {self.source, output})
