# SPDX-License-Identifier: GPL-3.0-or-later
"""A UTF-8 encoding signature must not hide authoritative XED records."""
from __future__ import annotations

from codecs import BOM_UTF8
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa.xed_model import XedFormatError, build_catalog, load_json, parse_xed_file

SOURCE = {"name": "intel-xed", "revision": "a" * 40,
          "url": "https://github.com/intelxed/xed", "license": "Apache-2.0",
          "default_scope": "base"}


class XedUtf8SignatureTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        base = self.root / "datafiles"
        ext = base / "extension"
        ext.mkdir(parents=True)
        self.base_config = base / "files.cfg"
        self.ext_config = ext / "files-extra.cfg"
        self.base_config.write_bytes(b"dec-instructions: a.txt\ndec-instructions: b.txt\n")
        self.ext_config.write_bytes(b"dec-instructions: c.txt\ndec-instructions: d.txt\n")
        self.base_file = base / "a.txt"
        self.ext_file = ext / "c.txt"
        for i, path in enumerate((self.base_file, base / "b.txt", self.ext_file, ext / "d.txt")):
            path.write_bytes(f"{{\nICLASS: SYNTH{i}\nPATTERN: 0x90\nOPERANDS:\n}}\n".encode())
        self.expected = {scope: build_catalog(self.root, SOURCE, scope) for scope in ("base", "all")}
        self.assertEqual(self.expected["base"]["statistics"]["source_files"], 2)
        self.assertEqual(self.expected["all"]["statistics"]["source_files"], 4)
        self.assertEqual(self.expected["all"]["statistics"]["catalogued_forms"], 4)

    def check_signature(self, path: Path, scopes: tuple[str, ...]) -> None:
        original = path.read_bytes()
        try:
            path.write_bytes(BOM_UTF8 + original)
            for scope in scopes:
                with self.subTest(scope=scope):
                    self.assertEqual(build_catalog(self.root, SOURCE, scope), self.expected[scope])
            self.assertEqual(path.read_bytes(), BOM_UTF8 + original)
        finally:
            path.write_bytes(original)
        self.assertEqual(build_catalog(self.root, SOURCE, "all"), self.expected["all"])

    def test_base_config_first_directive_not_lost(self) -> None:
        self.check_signature(self.base_config, ("base", "all"))

    def test_extension_config_first_directive_not_lost(self) -> None:
        self.check_signature(self.ext_config, ("all",))

    def test_base_record_opening_brace_and_provenance_preserved(self) -> None:
        self.check_signature(self.base_file, ("base", "all"))

    def test_extension_record_opening_brace_and_provenance_preserved(self) -> None:
        self.check_signature(self.ext_file, ("all",))

    def test_repeated_leading_signature_is_a_format_error(self) -> None:
        for path in (self.base_config, self.ext_config, self.base_file, self.ext_file):
            original = path.read_bytes()
            try:
                path.write_bytes(BOM_UTF8 * 2 + original)
                with self.subTest(path=path.name):
                    with self.assertRaisesRegex(XedFormatError, "repeated UTF-8 signature"):
                        build_catalog(self.root, SOURCE, "all")
                    self.assertEqual(path.read_bytes(), BOM_UTF8 * 2 + original)
            finally:
                path.write_bytes(original)
        self.assertEqual(build_catalog(self.root, SOURCE, "all"), self.expected["all"])

    def test_invalid_utf8_remains_an_error(self) -> None:
        self.base_file.write_bytes(BOM_UTF8 + b"\xff")
        with self.assertRaisesRegex(XedFormatError, "input is not UTF-8"):
            build_catalog(self.root, SOURCE, "base")

    def test_internal_codepoint_is_not_stripped(self) -> None:
        self.base_file.write_bytes(BOM_UTF8 + "{\nICLASS: SYNTH\nCOMMENT: a\ufeffb\n}\n".encode())
        record, = parse_xed_file(self.base_file, self.root)
        self.assertEqual(record.fields["COMMENT"][0].value, "a\ufeffb")
        self.assertEqual((record.start_line, record.end_line), (1, 4))

    def test_json_input_contract_unchanged(self) -> None:
        lock = self.root / "source.json"
        lock.write_bytes(BOM_UTF8 + b"{}")
        with self.assertRaisesRegex(XedFormatError, "invalid JSON"):
            load_json(lock)


if __name__ == "__main__":
    unittest.main()
