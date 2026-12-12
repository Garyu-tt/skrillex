# SPDX-License-Identifier: GPL-3.0-or-later
import unittest

from check_immediate_bytes import encode_immediate


class TestImmediateWidth(unittest.TestCase):
    def test_rejects_malformed_widths(self):
        for bits in (16, 32, 64):
            for width in (0, 7, 9, 17, 33, 65, 24, 40, -8, 16.0, True, '16'):
                with self.subTest(bits=bits, width=width), self.assertRaisesRegex(ValueError, 'invalid encoded immediate width'):
                    encode_immediate(1, {'bits_by_operand_size': {str(bits): width}}, bits)

    def test_valid_widths_preserve_signed_and_unsigned_bytes(self):
        for bits in (16, 32, 64):
            for width in (8, 16, 32, 64):
                read = {'bits_by_operand_size': {str(bits): width}}
                with self.subTest(bits=bits, width=width):
                    self.assertEqual(encode_immediate(-1, read, bits), b'\xff' * (width // 8))
                    self.assertEqual(encode_immediate(1 << (width - 1), read, bits), b'\0' * (width // 8 - 1) + b'\x80')

    def test_immediate_boundaries_do_not_wrap(self):
        for bits in (16, 32, 64):
            for width in (8, 16, 32, 64):
                read = {'bits_by_operand_size': {str(bits): width}}
                size = width // 8
                minimum = -(1 << (width - 1))
                maximum = (1 << width) - 1
                with self.subTest(bits=bits, width=width):
                    self.assertEqual(encode_immediate(minimum, read, bits), b'\0' * (size - 1) + b'\x80')
                    self.assertEqual(encode_immediate(maximum, read, bits), b'\xff' * size)
                    self.assertEqual(encode_immediate(0, read, bits), b'\0' * size)
                    for value in (minimum - 1, maximum + 1):
                        with self.assertRaises(OverflowError):
                            encode_immediate(value, read, bits)
