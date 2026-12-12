# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep XED configuration and instruction discovery inside the selected checkout."""
from pathlib import Path
import sys
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.xed_model import XedFormatError, discover_instruction_files


class XedDiscoveryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.parent = Path(temp.name).resolve()
        self.root = self.parent / "xed"
        self.data = self.root / "datafiles"
        self.data.mkdir(parents=True)
        self.config = self.data / "files.cfg"
        self.local = self.data / "local.txt"
        self.local.write_text("local", encoding="utf-8")
        self.external = self.parent / "outside.txt"
        self.external.write_text("external", encoding="utf-8")

    def symlink(self, link, target, directory=False):
        try:
            link.symlink_to(target, target_is_directory=directory)
        except (OSError, NotImplementedError) as error:
            self.skipTest(f"symbolic links unavailable: {error}")

    def assert_refused(self):
        for scope in ("base", "all"):
            with self.subTest(scope=scope), self.assertRaisesRegex(XedFormatError, "escapes XED root"):
                discover_instruction_files(self.root, scope)

    def test_relative_and_absolute_external_instruction_paths(self):
        for path in ("../../outside.txt", str(self.external)):
            with self.subTest(path=path):
                self.config.write_text(f"dec-instructions: {path}\n", encoding="utf-8")
                self.assert_refused()

    def test_external_instruction_symlink(self):
        self.symlink(self.data / "alias.txt", self.external)
        self.config.write_text("dec-instructions: alias.txt\n", encoding="utf-8")
        self.assert_refused()

    def test_external_configuration_symlink(self):
        external_config = self.parent / "outside.cfg"
        external_config.write_text("dec-instructions: local.txt\n", encoding="utf-8")
        self.symlink(self.config, external_config)
        self.assert_refused()

    def test_external_datafiles_symlink(self):
        self.local.unlink()
        self.data.rmdir()
        external_data = self.parent / "external-data"
        external_data.mkdir()
        (external_data / "files.cfg").write_text("dec-instructions: local.txt\n", encoding="utf-8")
        (external_data / "local.txt").write_text("external", encoding="utf-8")
        self.symlink(self.data, external_data, directory=True)
        self.assert_refused()

    def test_shared_in_tree_instruction_is_deduplicated(self):
        self.config.write_text("dec-instructions: local.txt\n", encoding="utf-8")
        child = self.data / "child"
        child.mkdir()
        (child / "files.cfg").write_text("dec-instructions: ../local.txt\n", encoding="utf-8")
        for scope in ("base", "all"):
            with self.subTest(scope=scope):
                self.assertEqual(discover_instruction_files(self.root, scope), [self.local])


if __name__ == "__main__":
    unittest.main()
