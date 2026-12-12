# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression tests for the MOV moffs assembler oracle."""
import copy
import shutil
import unittest

from check_moffs_bytes import verify


def forms():
    return [{"id": f"mov-{op:02x}", "iclass": "MOV", "patterns": [{
        "literal_bytes": [f"{op:02x}"], "explicit_immediate_reads": [],
        "moffs_bits_by_address_size": {"16": 16, "32": 32, "64": 64},
    }]} for op in range(0xa0, 0xa4)]


class MoffsOracleTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils required")
    def test_valid_catalog(self):
        verify(forms())

    def test_missing_and_duplicate_opcode(self):
        with self.assertRaisesRegex(ValueError, "expected MOV moffs opcodes"):
            verify(forms()[:-1])
        duplicate = forms()
        duplicate.append(copy.deepcopy(duplicate[0]))
        with self.assertRaisesRegex(ValueError, "unexpected moffs pattern"):
            verify(duplicate)

    def test_wrong_instruction_or_immediate(self):
        for field, value in (("iclass", "ADD"), ("explicit_immediate_reads", [{}])):
            with self.subTest(field=field):
                invalid = forms()
                target = invalid[0] if field == "iclass" else invalid[0]["patterns"][0]
                target[field] = value
                with self.assertRaisesRegex(ValueError, "unexpected moffs pattern"):
                    verify(invalid)

    def test_invalid_width_types_and_values(self):
        for width in (True, 16.0, "16", 0, 15, 17, 32, None):
            with self.subTest(width=width):
                invalid = forms()
                invalid[0]["patterns"][0]["moffs_bits_by_address_size"]["16"] = width
                with self.assertRaisesRegex(ValueError, "incorrect width for EASZ 16"):
                    verify(invalid)
