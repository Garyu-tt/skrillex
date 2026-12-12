# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import copy
import io
import shutil
import unittest

from check_immediate_bytes import verify


def fixture():
    def pattern(*widths, opcode=None):
        result = {"explicit_immediate_reads": [
            {"slot": slot, "bits_by_operand_size": dict(zip(("16", "32", "64"), width))}
            for slot, width in enumerate(widths)]}
        if opcode is not None:
            result["literal_bytes"] = [opcode]
        return result

    return [
        {"id": "xed:ddb3af822c76b8b42791b6e0", "patterns": [pattern((16, 16, 16), (8, 8, 8))]},
        {"id": "xed:f2dfcdd356a9c8ae6853a054", "patterns": [pattern((8, 8, 8))]},
        *[{"id": identity, "patterns": [pattern((8, 8, 8), (8, 8, 8), opcode="0X78"),
                                        pattern(opcode="0X79")]}
          for identity in ("xed:42e563b4bc23173c0de8b984", "xed:09604643ad8f89f0062cf2df")],
        {"id": "xed:3eca9bc104bb2460c15e4586", "patterns": [pattern((16, 32, 32))]},
        {"id": "xed:ebf56a9239ada55dd87525e9", "patterns": [pattern((16, 32, 64))]},
    ]


class ImmediateOracleTests(unittest.TestCase):
    def test_duplicate_ids_are_rejected_before_assembly(self):
        forms = fixture()
        with self.assertRaisesRegex(ValueError, "duplicate catalog form ID"):
            verify(forms + [copy.deepcopy(forms[0])])

    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils unavailable")
    def test_valid_catalog_and_noninteger_slots(self):
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify(fixture())
        self.assertEqual(len(output.getvalue().splitlines()), 28)
        for slot, invalid in ((0, False), (1, True), (0, 0.0), (1, 1.0)):
            with self.subTest(slot=slot, invalid=invalid):
                forms = fixture()
                forms[0]["patterns"][0]["explicit_immediate_reads"][slot]["slot"] = invalid
                with self.assertRaisesRegex(ValueError, "wrong immediate slots"):
                    verify(forms)
