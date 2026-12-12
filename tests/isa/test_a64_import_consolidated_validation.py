"""Regression for the combined A64 importer input validation fixes."""
import copy
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "isa"))
import import_a64


def fixture():
    leaf = {"_type": "Instruction.Instruction", "name": "EXAMPLE",
            "encoding": {"values": [{"range": {"start": 0, "width": 4},
                                     "value": {"value": "'10x1'"},
                                     "should_be_mask": {"value": "'0000'"}}]}}
    root = {"_type": "Instruction.InstructionSet", "name": "A64",
            "read_width": 32, "children": [leaf]}
    return {"_type": "Instruction.Instructions", "instructions": [root]}, {}


class CombinedValidation(unittest.TestCase):
    def test_valid_inventory(self):
        document, profile = fixture()
        catalog = import_a64.inventory(document, profile)
        self.assertEqual(catalog["entry_count"], 1)
        self.assertEqual(catalog["forms"][0]["fixed_bits"], {"mask": 13, "value": 9})
        self.assertEqual(catalog, import_a64.inventory(copy.deepcopy(document), profile))

    def test_invalid_names(self):
        for name in (None, True, 7, [], {}):
            with self.subTest(name=name):
                document, profile = fixture()
                document["instructions"][0]["children"][0]["name"] = name
                with self.assertRaisesRegex(ValueError, "name must be a string"):
                    import_a64.inventory(document, profile)

    def test_invalid_encoding_containers(self):
        for encoding in (False, 7, [], "", {}, {"values": {}},
                         {"values": ""}, {"values": [None]}, {"values": [1]}):
            with self.subTest(encoding=encoding):
                document, profile = fixture()
                document["instructions"][0]["children"][0]["encoding"] = encoding
                with self.assertRaisesRegex(ValueError, "invalid A64 encoding values"):
                    import_a64.inventory(document, profile)

    def test_nonfinite_document_and_profile(self):
        for value in (float("nan"), float("inf"), -float("inf")):
            for target in ("document", "profile"):
                with self.subTest(value=value, target=target):
                    document, profile = fixture()
                    (document if target == "document" else profile)["diagnostic"] = value
                    with self.assertRaises(ValueError):
                        import_a64.inventory(document, profile)


if __name__ == "__main__":
    unittest.main()
