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
    if not isinstance(direction, str) or direction not in {"left", "right"}:
        raise ValueError("direction must be left or right")
    if isinstance(width, bool) or not isinstance(width, int) or width not in {16, 32}:
        raise ValueError("only legacy 16/32-bit operands are in scope")
    mask = (1 << width) - 1
    if isinstance(raw_count, bool) or not isinstance(raw_count, int) or not 0 <= raw_count <= 0xFF:
        raise ValueError("raw_count must be an unsigned byte")
    for name, operand in (("destination", destination), ("source", source)):
        if isinstance(operand, bool) or not isinstance(operand, int) or not 0 <= operand <= mask:
            raise ValueError(f"{name} must fit the selected operand width")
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
                for raw in range(256):
                    with self.subTest(direction=direction, width=width, raw=raw):
                        result = reference_shift_double(direction, width, 0x8123, 0x4567, raw)
                        self.assertEqual(result["count"], raw & 0x1F)

    def test_direction_and_width_reject_non_scalar_types(self) -> None:
        for direction in (None, [], {}, True, 1):
            with self.subTest(direction=direction):
                with self.assertRaises(ValueError):
                    reference_shift_double(direction, 16, 0, 0, 1)  # type: ignore[arg-type]

        for width in (None, [], {}, True, False, 16.0, "16"):
            with self.subTest(width=width):
                with self.assertRaises(ValueError):
                    reference_shift_double("left", width, 0, 0, 1)  # type: ignore[arg-type]

    def test_raw_count_rejects_values_outside_unsigned_byte(self) -> None:
        for raw in (-1, 256, 1.5, True, False, "1", None):
            with self.subTest(raw=raw):
                with self.assertRaises(ValueError):
                    reference_shift_double("left", 16, 0x1234, 0x5678, raw)  # type: ignore[arg-type]

    def test_operands_reject_values_outside_selected_width(self) -> None:
        invalid = (-1, 1 << 16, 1.5, True, False, None)
        for operand_name in ("destination", "source"):
            for value in invalid:
                with self.subTest(operand=operand_name, value=value):
                    args = {"destination": 0x1234, "source": 0x5678}
                    args[operand_name] = value
                    with self.assertRaises(ValueError):
                        reference_shift_double("left", 16, **args, raw_count=1)  # type: ignore[arg-type]

        for width in (16, 32):
            limit = 1 << width
            for operand_name in ("destination", "source"):
                with self.subTest(width=width, operand=operand_name, value=limit):
                    args = {"destination": 0, "source": 0}
                    args[operand_name] = limit
                    with self.assertRaises(ValueError):
                        reference_shift_double("right", width, **args, raw_count=1)

    def test_defined_results_match_independent_concatenated_bit_window(self) -> None:
        for direction in ("left", "right"):
            for width in (16, 32):
                mask = (1 << width) - 1
                sign = 1 << (width - 1)
                patterns = (0, mask, 1, sign, sign - 1,
                            0xAAAAAAAA & mask, 0x55555555 & mask)
                for destination in patterns:
                    for source in patterns:
                        for count in range(1, min(width, 31) + 1):
                            with self.subTest(direction=direction, width=width,
                                              destination=destination, source=source,
                                              count=count):
                                result = reference_shift_double(
                                    direction, width, destination, source, count
                                )
                                if direction == "left":
                                    window = (destination << width) | source
                                    expected = (window << count >> width) & mask
                                    expected_cf = (window >> (2 * width - count)) & 1
                                else:
                                    window = (source << width) | destination
                                    expected = (window >> count) & mask
                                    expected_cf = (window >> (count - 1)) & 1
                                self.assertEqual(result["result"], expected)
                                self.assertEqual(result["flags"]["CF"], expected_cf)
                                self.assertEqual(result["flags"]["SF"], bool(expected & sign))
                                self.assertEqual(result["flags"]["ZF"], expected == 0)
                                self.assertEqual(result["flags"]["PF"],
                                                 (expected & 0xFF).bit_count() % 2 == 0)

    def test_one_hot_and_one_cold_basis_matches_bit_window(self) -> None:
        for direction in ("left", "right"):
            for width in (16, 32):
                mask = (1 << width) - 1
                for bit in range(width):
                    for destination, source in (
                        (1 << bit, 0),
                        (mask ^ (1 << bit), mask),
                        (0, 1 << bit),
                        (mask, mask ^ (1 << bit)),
                    ):
                        for count in range(1, min(width, 31) + 1):
                            with self.subTest(direction=direction, width=width, bit=bit,
                                              destination=destination, source=source, count=count):
                                actual = reference_shift_double(
                                    direction, width, destination, source, count
                                )
                                if direction == "left":
                                    window = (destination << width) | source
                                    expected = ((window << count) >> width) & mask
                                    expected_cf = (window >> (2 * width - count)) & 1
                                else:
                                    window = (source << width) | destination
                                    expected = (window >> count) & mask
                                    expected_cf = (window >> (count - 1)) & 1
                                self.assertEqual(actual["result"], expected)
                                self.assertEqual(actual["flags"]["CF"], expected_cf)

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
