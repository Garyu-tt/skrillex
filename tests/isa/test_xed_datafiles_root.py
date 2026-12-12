# SPDX-License-Identifier: GPL-3.0-or-later
"""Preserve root confinement before enumerating XED configuration paths."""
from pathlib import Path
import os
import sys
import tempfile
import unittest
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))
from tools.isa.xed_model import XedFormatError, discover_instruction_files


class DatafilesRootTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.parent = Path(temp.name).resolve()
        self.root = self.parent / "xed"
        self.root.mkdir()
        self.data = self.root / "datafiles"

    def link(self, target):
        try:
            self.data.symlink_to(target, target_is_directory=True)
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"directory symlinks unavailable: {error}")

    def test_external_directory_refused_before_discovery(self):
        outside = self.parent / "external"
        outside.mkdir()
        self.link(outside)
        for scope in ("base", "all"):
            with self.subTest(scope=scope), patch.object(Path, "rglob", side_effect=AssertionError("external enumeration")):
                with self.assertRaisesRegex(XedFormatError, "datafiles directory escapes XED root"):
                    discover_instruction_files(self.root, scope)

    def test_internal_directory_alias_and_relative_root(self):
        internal = self.root / "internal"
        internal.mkdir()
        expected = internal / "one.txt"
        expected.write_text("synthetic", encoding="utf-8")
        (internal / "files.cfg").write_text("dec-instructions: one.txt\n", encoding="utf-8")
        self.link(internal)
        for scope in ("base", "all"):
            with self.subTest(scope=scope):
                self.assertEqual(discover_instruction_files(self.root, scope), [expected])
                self.assertEqual(discover_instruction_files(Path(os.path.relpath(self.root)), scope), [expected])


if __name__ == "__main__":
    unittest.main()
