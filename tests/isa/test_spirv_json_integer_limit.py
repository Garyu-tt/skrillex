# SPDX-License-Identifier: GPL-3.0-or-later
import sys
import unittest
from tools.isa.spirv_model import parse_json_bytes, SpirvFormatError


class SpirvIntegerConversionTests(unittest.TestCase):
    @unittest.skipUnless(hasattr(sys, "set_int_max_str_digits"), "requires integer digit limit")
    def test_integer_conversion_error_is_a_format_error(self):
        previous = sys.get_int_max_str_digits()
        try:
            sys.set_int_max_str_digits(640)
            for literal in (b"9" * 641, b"-" + b"9" * 641):
                with self.subTest(literal=literal[:1]):
                    with self.assertRaisesRegex(SpirvFormatError, "fixture: invalid JSON"):
                        parse_json_bytes(b'{"value":' + literal + b'}', "fixture")
                    self.assertEqual(parse_json_bytes(b'{"value":42}', "fixture"), {"value": 42})
            self.assertEqual(parse_json_bytes(b"9" * 640, "fixture"), 10**640 - 1)
            for data, message in ((b'{"a":1,"a":2}', "duplicate JSON object key"),
                                  (b"NaN", "non-standard JSON constant"),
                                  (b"[", "fixture: invalid JSON")):
                with self.subTest(data=data), self.assertRaisesRegex(SpirvFormatError, message):
                    parse_json_bytes(data, "fixture")
        finally:
            sys.set_int_max_str_digits(previous)


if __name__ == "__main__":
    unittest.main()
