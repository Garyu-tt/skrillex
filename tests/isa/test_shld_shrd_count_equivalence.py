# SPDX-License-Identifier: GPL-3.0-or-later
"""Metamorphic count-mask checks for the bounded SHLD/SHRD oracle."""

from __future__ import annotations

import unittest

from test_shld_shrd_reference import reference_shift_double


class LegacyDoubleShiftCountEquivalenceTests(unittest.TestCase):
    def test_raw_byte_counts_are_equivalent_to_their_five_bit_value(self) -> None:
        patterns = (
            (0x0000, 0x0000),
            (0xFFFF, 0xFFFF),
            (0x8001, 0x7FFE),
            (0x1234, 0xABCD),
        )
        for direction in ("left", "right"):
            for width in (16, 32):
                mask = (1 << width) - 1
                width_patterns = tuple(
                    (destination & mask, source & mask)
                    for destination, source in patterns
                )
                for raw_count in range(256):
                    masked_count = raw_count & 0x1F
                    for destination, source in width_patterns:
                        with self.subTest(
                            direction=direction,
                            width=width,
                            raw_count=raw_count,
                            destination=destination,
                            source=source,
                        ):
                            raw = reference_shift_double(
                                direction, width, destination, source, raw_count
                            )
                            masked = reference_shift_double(
                                direction, width, destination, source, masked_count
                            )
                            self.assertEqual(raw, masked)


if __name__ == "__main__":
    unittest.main()
