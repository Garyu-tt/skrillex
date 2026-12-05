# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import tempfile
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.isa.xed_model import XedFormatError, discover_instruction_files


class MandatoryBaseDirectiveTests(unittest.TestCase):
    def test_malformed_late_base_directive_cannot_be_hidden_by_valid_extension(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            datafiles = root / "datafiles"
            extension = datafiles / "extension"
            extension.mkdir(parents=True)
            base = datafiles / "base.txt"
            extra = extension / "extra.txt"
            base.write_text("# base\n", encoding="utf-8")
            extra.write_text("# extension\n", encoding="utf-8")
            ext_config = extension / "files-extra.cfg"
            ext_config.write_text("dec-instructions: extra.txt\n", encoding="utf-8")
            config = datafiles / "files.cfg"
            valid = b"dec-instructions: base.txt\n"
            expected = {"base": [base], "all": [base, extra]}
            cases = (
                (b"dec-instructions: # no path\n", "empty dec-instructions path"),
                (b'dec-instructions: "base.txt\n', "mismatched dec-instructions path quotes"),
                (b"dec-instructions: base\x00.txt\n", "NUL in dec-instructions path"),
            )
            for scope in ("base", "all"):
                config.write_bytes(valid)
                self.assertEqual(discover_instruction_files(root, scope), expected[scope])
                for directive, diagnostic in cases:
                    with self.subTest(scope=scope, diagnostic=diagnostic):
                        malformed = valid + directive
                        config.write_bytes(malformed)
                        with self.assertRaises(XedFormatError) as caught:
                            discover_instruction_files(root, scope)
                        self.assertEqual(str(caught.exception), f"{config}:2: {diagnostic}")
                        self.assertEqual(config.read_bytes(), malformed)
                        self.assertEqual(ext_config.read_bytes(), b"dec-instructions: extra.txt\n")
                        config.write_bytes(valid)
                        self.assertEqual(discover_instruction_files(root, scope), expected[scope])


if __name__ == "__main__":
    unittest.main()
