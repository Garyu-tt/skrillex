# SPDX-License-Identifier: GPL-3.0-or-later
"""The byte oracle must not silently truncate an out-of-range fixture value."""
import unittest

from check_immediate_bytes import encode_immediate


class ImmediateEncodingBounds(unittest.TestCase):
    def test_exact_signed_and_unsigned_endpoints(self):
        for bits in (16, 32, 64):
            for width in (8, 16, 32, 64):
                size = width // 8
                read = {"bits_by_operand_size": {str(b): width if b == bits else 8
                                                for b in (16, 32, 64)}}
                for value, expected in (
                    (0, b"\0" * size),
                    ((1 << width) - 1, b"\xff" * size),
                    (-(1 << (width - 1)), b"\0" * (size - 1) + b"\x80"),
                    (-1, b"\xff" * size),
                    ((1 << (width - 1)) - 1, b"\xff" * (size - 1) + b"\x7f"),
                ):
                    with self.subTest(bits=bits, width=width, value=value):
                        self.assertEqual(encode_immediate(value, read, bits), expected)

    def test_out_of_range_values_never_wrap(self):
        for bits in (16, 32, 64):
            for width in (8, 16, 32, 64):
                read = {"bits_by_operand_size": {str(b): width if b == bits else 8
                                                for b in (16, 32, 64)}}
                for value in (1 << width, -(1 << (width - 1)) - 1):
                    with self.subTest(bits=bits, width=width, value=value):
                        with self.assertRaises(OverflowError):
                            encode_immediate(value, read, bits)
