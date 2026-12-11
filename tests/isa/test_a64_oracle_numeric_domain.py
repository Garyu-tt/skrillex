# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject noncanonical numeric encodings without emitting partial ALU evidence."""
from contextlib import redirect_stdout
from io import StringIO
import unittest
from check_a64_alu_catalog import cases, verify


class OracleNumericDomainTests(unittest.TestCase):
    def test_exact_integer_domain_for_every_fixture(self):
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        mask = 0xffffffff
        rows = [{'path': ['A64', name], 'id': f'a64:{i:024x}',
                 'fixed_bits': {'mask': mask, 'value': word},
                 'target_state': 'unclassified'}
                for i, ((name, _), word) in enumerate(zip(cases(), words))]
        self.assertEqual(len(rows), len(words))
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        for i, (row, word) in enumerate(zip(rows, words)):
            for field, original in (('mask', mask), ('value', word)):
                for bad in (float(original), str(original), True, False, None,
                            [], {}, -1, original + (1 << 32)):
                    fixed = dict(row['fixed_bits'], **{field: bad})
                    mutated = rows[:i] + [dict(row, fixed_bits=fixed)] + rows[i+1:]
                    with self.subTest(index=i, field=field, bad=bad):
                        with redirect_stdout(StringIO()) as out:
                            with self.assertRaisesRegex(ValueError, row['path'][-1] + ': incompatible profile or fixed bits'):
                                verify({'forms': mutated}, code, code)
                        self.assertEqual(out.getvalue(), '')
                        with redirect_stdout(StringIO()) as out:
                            verify({'forms': rows}, code, code)
                        self.assertEqual(out.getvalue(), expected)


if __name__ == '__main__':
    unittest.main()
