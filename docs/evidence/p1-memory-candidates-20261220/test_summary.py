# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic projections only."""
import unittest
from summary import FIELDS, interval


def point(n, counters, **changes):
    common = dict(retired=8_000_000*n, calls=1000*n, final=0, overflow=0)
    fixed = dict(common, version=2, hit_full=counters[0], fetch_ad_commits=counters[6])
    memory = dict(common, version=1, **dict(zip(FIELDS,counters)))
    memory.update(changes)
    return fixed, memory


class Summary(unittest.TestCase):
    def test_synthetic(self):
        d = interval(point(2,[14,8747,9,3,5,966,2,34]))
        self.assertEqual(d['modeled_copy_bytes_avoided'],932)
        self.assertEqual(d['not_staged'],1)
        self.assertEqual(d['eligible_of_full'],9/14)
        self.assertIsNone(interval(point(1,[0]*8))['eligible_of_full'])

    def test_negative_net(self):
        a = point(1,[1,960,1,0,1,943,0,0])
        b = point(2,[2,977,2,0,2,943,1,17])
        self.assertEqual(interval(b,a)['modeled_copy_bytes_avoided'],-17)

    def test_reject(self):
        c = [1,960,1,0,1,943,0,0]
        for bad in (dict(overflow=1),dict(retired=9),dict(earlier_way=1),dict(staged=0),
                    dict(extra_probe_bytes=17),dict(eligible_full=0),dict(shorter_bytes=945),
                    dict(paged_full_bytes=958),dict(version=2),dict(unexpected=0)):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                interval(point(1,c,**bad))
        with self.assertRaises(ValueError):
            interval(point(2,[2,977,2,0,2,943,1,17]),point(1,c,shorter_bytes=944))
        a = point(1,c)
        a[0]['overflow'] = 1
        with self.assertRaises(ValueError):
            interval(a)


if __name__ == '__main__':
    unittest.main()
