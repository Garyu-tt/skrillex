# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay the released QEMU bracket data and reject mutations without running QEMU."""
import copy
import json
from pathlib import Path
import unittest

import balanced as b

HERE = Path(__file__).resolve().parent


class Analysis(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads((HERE/'measurements.json').read_bytes(), object_pairs_hook=b.unique)

    def test_summary(self):
        stats = b.analyze(self.doc)
        self.assertEqual(stats, json.loads((HERE/'summary.json').read_bytes()))
        for variant in stats.values():
            for scenario in variant.values():
                self.assertEqual(scenario['pairs'],16)

    def test_factorial(self):
        trials = self.doc['trials']
        self.assertEqual(len(trials),32)
        self.assertEqual(sum(len(p['rows']) for t in trials for p in t['processes']),640)
        for i in range(4):
            block = [(t['candidate'],t['first'],t['clear_first']) for t in trials if t['cycle']==i]
            self.assertEqual(len(block),len(set(block)))
            self.assertEqual(sorted(block),[(a,l,c) for a in range(2) for l in range(2)
                                            for c in range(2)])

    def test_warmup_and_timed_counters(self):
        doc = copy.deepcopy(self.doc)
        for n in (0,1,2,9):
            row = doc['trials'][0]['processes'][1]['rows'][n]
            for k in range(len(row)-1):
                row[k] += 1
                with self.assertRaises(ValueError):
                    b.validate(doc)
                row[k] -= 1
            ns = row[-1]
            for bad in (0,True,10**18):
                row[-1] = bad
                with self.assertRaises(ValueError):
                    b.validate(doc)
            row[-1] = ns

    def test_order_and_omissions(self):
        for field in ('cycle','first','candidate','clear_first'):
            doc = copy.deepcopy(self.doc)
            doc['trials'][3][field] ^= 1
            with self.assertRaises(ValueError):
                b.validate(doc)
        for change in ('mode','missing','clock','swap'):
            doc = copy.deepcopy(self.doc)
            pair = doc['trials'][0]['processes']
            if change == 'mode':
                pair[1]['mode'] ^= 1
            elif change == 'missing':
                pair[0]['rows'].pop()
            elif change == 'clock':
                pair[1]['start_ns'] = pair[0]['end_ns'] - 1
            else:
                pair.reverse()
            with self.assertRaises(ValueError):
                b.validate(doc)

    def test_duplicate_keys(self):
        with self.assertRaises(ValueError):
            b.unique([('first',0),('first',1)])


if __name__ == '__main__':
    unittest.main()
