# SPDX-License-Identifier: GPL-3.0-or-later
"""The moffs byte oracle must establish its opcode inventory before assembly."""
import contextlib
import copy
import io
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify


def forms():
    return [{"id": f"fixture:{opcode:02x}", "iclass": "MOV", "patterns": [{
        "literal_bytes": [f"0x{opcode:02x}"],
        "moffs_bits_by_address_size": {"16": 16, "32": 32, "64": 64},
        "explicit_immediate_reads": [],
    }]} for opcode in range(0xa0, 0xa4)]


class MoffsOpcodeInventoryTests(unittest.TestCase):
    def test_rejects_missing_or_ambiguous_literal_opcodes_before_assembly(self):
        for index in range(4):
            for literals in ([], ["0xA0", "0xA1"]):
                with self.subTest(index=index, literals=literals):
                    catalog = forms()
                    catalog[index]["patterns"][0]["literal_bytes"] = literals
                    with patch("check_moffs_bytes.subprocess.run") as run:
                        with self.assertRaises(ValueError):
                            verify(catalog)
                        run.assert_not_called()

    def test_rejects_incomplete_or_repeated_opcode_inventory_before_assembly(self):
        for index in range(4):
            for duplicate in (False, True):
                with self.subTest(index=index, duplicate=duplicate):
                    catalog = forms()
                    if duplicate:
                        catalog[index]["patterns"].append(copy.deepcopy(catalog[index]["patterns"][0]))
                    else:
                        del catalog[index]
                    with patch("check_moffs_bytes.subprocess.run") as run:
                        with self.assertRaises(ValueError):
                            verify(catalog)
                        run.assert_not_called()

    def test_non_moffs_alternatives_do_not_count_as_extra_opcodes(self):
        catalog = forms()
        for form in catalog:
            form["patterns"].insert(0, {"moffs_bits_by_address_size": None,
                                        "literal_bytes": ["0x8b"],
                                        "explicit_immediate_reads": []})
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            verify(catalog)
        self.assertIn("40 assembler comparisons across 4 MOV moffs forms", output.getvalue())
