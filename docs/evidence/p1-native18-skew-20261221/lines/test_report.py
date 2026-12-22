#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the aggregate checks with no compiler or emulator."""
import json
from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import report as r


class Checks(unittest.TestCase):
    def test_pairing(self):
        delta = r.pair([4,64,68,0,0], [4,64,0,4096,0])
        self.assertEqual(delta, dict(common=[2,68,2], saved=[1,68,2], lost=[1,4096,64]))
        self.assertEqual(r.bucket([4096]+[4112]*5), [6,24656,389])
        for a,b in [([],[]), ([0],[]), ([32],[36])]:
            with self.assertRaises(ValueError):
                r.pair(a,b)

    def test_published(self):
        data = json.loads((HERE/'result.json').read_bytes())
        self.assertEqual(data['controls']['boundaries'], [6,24656,389])
        self.assertEqual(data['controls']['fallback'][0], 1)
        for path in r.PATHS:
            cases = data['intervals'][path]
            self.assertEqual(set(cases), set(r.CASES))
            for c, exp in zip(r.CASES, [(160,5),(2,2),(4,67),(4,4)]):
                row = cases[c]
                delta = row['paired']
                for owner, edge, expected in zip(r.PROFILES, ('saved','lost'), exp):
                    x = row[owner]
                    self.assertEqual(x['syncs'], expected)
                    self.assertEqual([x['syncs'],x['bytes'],x['lines']],
                                     [a+b for a,b in zip(delta['common'], delta[edge])])
                    self.assertEqual(x['lines'], x['distinct_lines'] + x['revisits'])
                    self.assertTrue(0 < x['distinct_bytes'] <= x['bytes'])
                    self.assertTrue(0 < x['slots'] <= x['syncs'])


if __name__ == '__main__':
    unittest.main()
