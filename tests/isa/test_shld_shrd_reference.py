# SPDX-License-Identifier: GPL-3.0-or-later
"""Reference-only SHLD/SHRD semantics for the bounded legacy 16/32-bit batch.

This is an independent acceptance oracle, not evidence that the decoder or
AArch64 emitter implements either instruction.
"""
from __future__ import annotations

import unittest


UNDEFINED = object()


def reference_shift_double(
    direction: str, width: int, destination: int, source: int, raw_count: int
) -> dict[str, object]:
    if direction not in {"left", "right"}:
        raise ValueError("direction must be left or right")
    if width not in {16, 32}:
        raise ValueError("only legacy 16/32-bit operands are in scope")
    mask = (1 << width) - 1
    destination &= mask
    source &= mask
    count = raw_count & 0x1F
    if count == 0:
        return {
            "count": 0,
            "result": destination,
            "flags": {name: UNDEFINED for name in ("CF", "OF", "SF", "ZF", "AF", "PF")},
            "preserve_flags": True,
            "defined_flags": frozenset(),
        }
    if count > width:
        return {
            "count": count,
            "result": UNDEFINED,
            "flags": {name: UNDEFINED for name in ("CF", "OF", "SF", "ZF", "AF", "PF")},
            "preserve_flags": False,
            "defined_flags": frozenset(),
        }

    sign = 1 << (width - 1)
    if direction == "left":
        result = ((destination << count) | (source >> (width - count))) & mask
        carry = (destination >> (width - count)) & 1
        overflow = ((result & sign) != 0) ^ bool(carry) if count == 1 else UNDEFINED
    else:
        result = ((destination >> count) | (source << (width - count))) & mask
        carry = (destination >> (count - 1)) & 1
        overflow = bool(destination & sign) ^ bool(result & sign) if count == 1 else UNDEFINED

    low_byte = result & 0xFF
    parity = low_byte.bit_count() % 2 == 0
    flags = {
        "CF": carry,
        "OF": overflow,
        "SF": bool(result & sign),
        "ZF": result == 0,
        "AF": UNDEFINED,
        "PF": parity,
    }
    defined = frozenset(name for name, value in flags.items() if value is not UNDEFINED)
    return {
        "count": count,
        "result": result,
        "flags": flags,
        "preserve_flags": False,
        "defined_flags": defined,
    }


class LegacyDoubleShiftReferenceTests(unittest.TestCase):
    def test_immediate_and_cl_share_five_bit_count_mask(self) -> None:
        for direction in ("left", "right"):
            for width in (16, 32):
                for raw in (0, 1, 15, 16, 17, 31, 32, 33, 0xFF):
                    with self.subTest(direction=direction, width=width, raw=raw):
                        self.assertEqual(
                            reference_shift_double(direction, width, 0x8123, 0x4567, raw),
                            reference_shift_double(direction, width, 0x8123, 0x4567, raw & 0x1F),
                        )

    def test_zero_count_preserves_destination_and_flags(self) -> None:
        for direction in ("left", "right"):
            for width in (16, 32):
                result = reference_shift_double(direction, width, 0xA55A, 0x1234, 0x20)
                self.assertEqual(result["result"], 0xA55A & ((1 << width) - 1))
                self.assertTrue(result["preserve_flags"])
                self.assertEqual(result["defined_flags"], frozenset())

    def test_sixteen_bit_counts_above_width_are_undefined(self) -> None:
        for direction in ("left", "right"):
            for count in range(17, 32):
                with self.subTest(direction=direction, count=count):
                    result = reference_shift_double(direction, 16, 0x9234, 0x5678, count)
                    self.assertIs(result["result"], UNDEFINED)
                    self.assertEqual(result["defined_flags"], frozenset())

    def test_defined_counts_publish_carry_and_szp(self) -> None:
        for direction in ("left", "right"):
            for width in (16, 32):
                for count in (1, 15, 16) if width == 16 else (1, 15, 16, 31):
                    with self.subTest(direction=direction, width=width, count=count):
                        result = reference_shift_double(direction, width, 0x8123, 0x4567, count)
                        self.assertIn("CF", result["defined_flags"])
                        self.assertIn("SF", result["defined_flags"])
                        self.assertIn("ZF", result["defined_flags"])
                        self.assertIn("PF", result["defined_flags"])
                        self.assertNotIn("AF", result["defined_flags"])
                        if count == 1:
                            self.assertIn("OF", result["defined_flags"])
                        else:
                            self.assertNotIn("OF", result["defined_flags"])

    def test_directional_carry_comes_from_destination(self) -> None:
        left = reference_shift_double("left", 16, 0x8001, 0x0000, 1)
        right = reference_shift_double("right", 16, 0x0001, 0x8000, 1)
        self.assertEqual(left["flags"]["CF"], 1)
        self.assertEqual(right["flags"]["CF"], 1)


if __name__ == "__main__":
    unittest.main()
