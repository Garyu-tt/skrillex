"""Cross-check sign and per-field admission independently of the compiler."""
import json
from pathlib import Path
import unittest

import audit_mixed as audit


class TestPair(unittest.TestCase):
    def setUp(self):
        d = json.loads((Path(__file__).parent/'mixed.json').read_text())
        self.base = d['profiles']['base']
        self.ahead = d['profiles']['ahead']
        self.logs = [
            'select %d %s' % (r['clear_A'], ' '.join(str(r['counters'][k]) for k in audit.KEYS))
            for r in d['comparison']
        ]
        self.expected = d['comparison']
        self.assertEqual(self.base, d['profiles']['counter'])

    def verify(self, rows):
        return audit.compare('\n'.join(rows), self.base, self.ahead)

    def test_signed(self):
        r = self.verify(self.logs)
        self.assertEqual(r, self.expected)
        self.assertEqual([x['predicted'] for x in r], [120704, -2176])

    def test_every_field(self):
        for i in range(2):
            for j in range(len(audit.KEYS)):
                rows = self.logs[:]
                fields = rows[i].split()
                fields[2+j] = str(int(fields[2+j]) + 1)
                rows[i] = ' '.join(fields)
                with self.assertRaises(ValueError):
                    self.verify(rows)

    def test_pair_order(self):
        for rows in [self.logs[::-1], self.logs[:1], self.logs*2, self.logs[:1]*2]:
            with self.assertRaises(ValueError):
                self.verify(rows)

    def test_measurement_off_by_one(self):
        for variant in (self.base, self.ahead):
            for row in variant:
                row['exec_bytes'] += 1
                with self.assertRaises(ValueError):
                    self.verify(self.logs)
                row['exec_bytes'] -= 1


if __name__ == '__main__':
    unittest.main()
