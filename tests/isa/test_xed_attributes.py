# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression for repeated XED metadata; no instruction support is inferred."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools.isa.xed_model import normalize_record, parse_records

REVISION = "65b44abb914477fa25fbe78f0dcc6abd4d6586f1"
SOURCE = "datafiles/synthetic-attributes.txt"
PREFIX = "{\nICLASS: NOP\nIFORM: NOP_90\nPATTERN: 0x90\n"


def parse(attributes):
    record, = parse_records(PREFIX + attributes + "}\n", SOURCE)
    return record, normalize_record(record, REVISION)


class RepeatedAttributesTests(unittest.TestCase):
    def test_order_and_occurrence_boundaries(self):
        record, form = parse("ATTRIBUTES: FIRST  SECOND\nATTRIBUTES: FIRST THIRD\n")
        self.assertEqual([(v.line, v.value) for v in record.fields["ATTRIBUTES"]],
                         [(5, "FIRST SECOND"), (6, "FIRST THIRD")])
        self.assertEqual(form["fields"]["ATTRIBUTES"], ["FIRST SECOND", "FIRST THIRD"])
        self.assertEqual(form["attributes"], ["FIRST", "SECOND", "FIRST", "THIRD"])
        self.assertEqual(form["provenance"], [{"project": "intel-xed", "revision": REVISION,
                                              "file": SOURCE, "line": 1, "end_line": 7}])

    def test_attributes_do_not_change_encoding_identity(self):
        _, baseline = parse("")
        for attributes in ("ATTRIBUTES: FIRST\n", "ATTRIBUTES: SECOND\nATTRIBUTES: FIRST\n",
                           "ATTRIBUTES:\n", "ATTRIBUTES: FIRST FIRST\n"):
            with self.subTest(attributes=attributes):
                _, form = parse(attributes)
                self.assertEqual(form["id"], baseline["id"])
                self.assertEqual(form["patterns"], baseline["patterns"])
                self.assertEqual(form["state"], "catalogued")

    def test_empty_occurrences_are_preserved_without_inventing_tokens(self):
        _, form = parse("ATTRIBUTES:\nATTRIBUTES: FIRST\nATTRIBUTES:   \n")
        self.assertEqual(form["fields"]["ATTRIBUTES"], ["", "FIRST", ""])
        self.assertEqual(form["attributes"], ["FIRST"])


if __name__ == "__main__":
    unittest.main()
