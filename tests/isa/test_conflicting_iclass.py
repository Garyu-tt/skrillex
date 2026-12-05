# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.isa.xed_model import XedFormatError, normalize_record, parse_records


class ConflictingIclassTests(unittest.TestCase):
    def normalize(self, *values):
        text = '\n\n{\n' + ''.join(f'ICLASS: {value}\n' for value in values) + '}\n'
        record, = parse_records(text, 'datafiles/synthetic.xed.txt')
        return normalize_record(record, '0' * 40)

    def test_conflicting_iclasses_refused(self):
        for values in [('ADD', 'SUB'), ('SUB', 'ADD'), ('ADD', 'ADD', 'SUB')]:
            with self.subTest(values=values):
                with self.assertRaisesRegex(XedFormatError, r'datafiles/synthetic\.xed\.txt:3: conflicting ICLASS'):
                    self.normalize(*values)

    def test_single_and_identical_iclasses_preserved(self):
        for values in [('ADD',), ('ADD', 'ADD'), ('ADD', ' ADD ')]:
            with self.subTest(values=values):
                form = self.normalize(*values)
                self.assertEqual(form['iclass'], 'ADD')
                self.assertEqual(form['fields']['ICLASS'], ['ADD'] * len(values))
        self.assertIsNone(self.normalize())


if __name__ == '__main__':
    unittest.main()
