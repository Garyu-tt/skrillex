# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent flag-vector checks for the legacy SHLD/SHRD reference oracle."""
from __future__ import annotations

import unittest

from test_shld_shrd_reference import reference_shift_double


class LegacyDoubleShiftOverflowFlagTests(unittest.TestCase):
    def test_shld_overflow_is_result_sign_xor_carry_for_count_one(self) -> None:
        vectors = (
            (0x4000, 0x0000, 0x8000, 0),
            (0x8000, 0x0000, 0x0000, 1),
            (0xC000, 0x0000, 0x8000, 1),
            (0x0000, 0x8000, 0x0001, 0),
        )
        for destination, source, expected_result, expected_carry in vectors:
            with self.subTest(destination=destination, source=source):
                result = reference_shift_double("left", 16, destination, source, 1)
                self.assertEqual(result["result"], expected_result)
                self.assertEqual(result["flags"]["CF"], expected_carry)
                self.assertEqual(result["flags"]["OF"], bool(expected_result & 0x8000) ^ bool(expected_carry))

    def test_shrd_overflow_is_original_sign_xor_result_sign_for_count_one(self) -> None:
        vectors = (
            (0x8000, 0x0000, 0x4000, 0),
            (0x0000, 0x8000, 0x4000, 0),
            (0x0001, 0x0000, 0x0000, 1),
            (0xFFFF, 0x0000, 0x7FFF, 1),
        )
        for destination, source, expected_result, expected_carry in vectors:
            with self.subTest(destination=destination, source=source):
                result = reference_shift_double("right", 16, destination, source, 1)
                self.assertEqual(result["result"], expected_result)
                self.assertEqual(result["flags"]["CF"], expected_carry)
                self.assertEqual(result["flags"]["OF"], bool(destination & 0x8000) ^ bool(expected_result & 0x8000))

    def test_overflow_is_undefined_for_counts_other_than_one(self) -> None:
        for direction in ("left", "right"):
            for count in (2, 15, 16):
                with self.subTest(direction=direction, count=count):
                    result = reference_shift_double(direction, 16, 0x9234, 0x5678, count)
                    self.assertNotIn("OF", result["defined_flags"])


if __name__ == "__main__":
    unittest.main()
