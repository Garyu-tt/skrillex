# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay checks for the one saved result. No build, VM or benchmark."""
import copy
import json
import os
from pathlib import Path
import unittest

import review


class Regression(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.path = Path(os.environ.get('A57_RESULT',Path(__file__).with_name('measurements.json')))
        cls.result = review.load(cls.path)
        cls.doc = json.loads(cls.path.read_bytes(), object_pairs_hook=review.unique)

    def test_record(self):
        self.assertEqual(self.result,json.loads(Path(__file__).with_name('result.json').read_bytes()))
        for key in ('A_set','A_cleared'):
            self.assertEqual(self.result[key]['slower_pair_numbers'],[6,8])
        self.assertEqual(self.result['clear_vs_set_ratio_of_ratios']['lower'],4)

    def test_each_counter(self):
        for a,row in enumerate(self.doc['checked']):
            for c,values in enumerate(row):
                for name in values:
                    case = copy.deepcopy(self.doc)
                    case['checked'][a][c][name] += 1
                    with self.assertRaises(ValueError):
                        review.analyze(case)

    def test_shape_and_labels(self):
        for k,v in [('syntax',1),('timed_pairs',4),('commit','0'*40),('order','BA/AB'),
                    ('retired_per_measurement',8192),('median_change_pct',[-15,-14]),
                    ('timed_raw_ns',self.doc['timed_raw_ns'][:-1]),
                    ('extra','not a known field')]:
            with self.assertRaises(ValueError):
                review.analyze(dict(self.doc,**{k:v}))
        with self.assertRaises(ValueError):
            json.loads('{"calls":128,"calls":128}',object_pairs_hook=review.unique)

    def test_bad_thread_times(self):
        for value in (0,-1,None,True,1.0,60_000_000_001):
            case = copy.deepcopy(self.doc)
            case['timed_raw_ns'][7][0][1] = value
            with self.assertRaises(ValueError):
                review.analyze(case)

    def test_order_effect_is_detectable_even_if_pooled_medians_do_not_move(self):
        case = copy.deepcopy(self.doc)
        case['timed_raw_ns'].reverse()
        swapped = review.analyze(case)
        for k in ('A_set','A_cleared'):
            self.assertEqual(swapped[k]['off_first_median_pct'],self.result[k]['on_first_median_pct'])
            self.assertEqual(swapped[k]['min_q1_median_q3_max_pct'],
                             self.result[k]['min_q1_median_q3_max_pct'])


if __name__ == '__main__':
    unittest.main()
