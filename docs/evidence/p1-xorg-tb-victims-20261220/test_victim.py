# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline model checks. No external programs are started."""
from array import array
import json
from pathlib import Path
import random
import unittest
from unittest.mock import patch

import victim as v


class Checks(unittest.TestCase):
    def test_budget(self):
        cache = v.Cache([1], policy='side')
        self.assertEqual([i for i, r in enumerate(cache.rows) if len(r) == 1],
                         list(range(95, 768, 96)))
        self.assertEqual(sum(map(len, cache.rows)) + len(cache.side), 1536)
        with self.assertRaises(ValueError):
            v.Cache([1], policy='side', slots=12, reserve=4)

    def test_two_and_four_ways_against_recorder(self):
        rng = random.Random(9507)
        pcs = rng.sample(range(1 << 30), 1981)
        seq = list(range(len(pcs))) + [rng.randrange(len(pcs)) for _ in range(12980)]
        for mix in (v.tb.original, v.tb.mixed):
            for ways in (2, 4):
                obs = v.Cache(pcs, mix, ways).simulate(seq, 0)[0]
                self.assertEqual(obs, v.tb.lru(seq, pcs, 1536, ways, mix))
                if ways == 2:
                    rows = v.paired.rows(pcs, mix)
                    self.assertEqual(obs, bytearray(v.paired.access(rows[t], t) for t in seq))

    def test_exchange_and_invalidation(self):
        # Four slots. Two in set zero, one in set one, one shared.
        cache = v.Cache([0,2,4,1,3], lambda x: x, policy='side', slots=4, reserve=1)
        result = [cache.access(t) for t in (0,1,2,0,1)]
        self.assertEqual(result, [1,1,1,0,0])
        self.assertEqual((cache.main_checks, cache.side_checks, cache.hits), (10,5,2))
        self.assertEqual((cache.rows[0], cache.side), ([1,0], [2]))
        cache.invalidate(2)
        self.assertEqual(cache.access(2), 1)
        cache.invalidate(2)
        self.assertEqual(cache.access(2, publish=False), 1)
        self.assertNotIn(2, cache.rows[0]+cache.side)
        cache.reset()
        self.assertEqual(cache.cursor, 0)
        self.assertEqual(cache.rows, [[None, None], [None]])
        self.assertEqual(cache.side, [None])

    def test_round_robin_and_failed_publication(self):
        cache = v.Cache([0,2,4,6,8], lambda x:x, policy='side', slots=4, reserve=2)
        for t in (0,1,2,3):
            self.assertEqual(cache.access(t), 1)
        self.assertEqual((cache.rows[0], cache.side, cache.cursor), ([3],[2,1],1))
        self.assertEqual(cache.access(4, publish=False), 1)
        self.assertEqual((cache.rows[0], cache.side), ([None], [2,3]))
        self.assertEqual(cache.access(2), 0)
        self.assertEqual((cache.rows[0], cache.side), ([2], [None,3]))

    def test_independent_physical_slot_permutation(self):
        # A separate oracle uses physical slots and timestamps for recency.
        # Promotion must never move compiled bytes or duplicate a slot ID.
        rng = random.Random(47468)
        pcs = rng.sample(range(1 << 28), 125)
        cache = v.Cache(pcs, policy='side', slots=48, reserve=4)
        rows = [list(range(2*i, 2*i+2)) for i in range(24)]
        side = [rows[i].pop() for i in (5,11,17,23)]
        cursor = 0
        physical, stamp = [None]*48, [0]*48
        for clock in range(4096):
            tag = rng.randrange(125)
            if clock % 37 == 0:
                cache.invalidate(tag)
                if tag in physical:
                    physical[physical.index(tag)] = None
            row = rows[v.tb.mixed(pcs[tag]) % 24]
            cold = tag not in physical
            publish = clock % 53 != 0
            old = None if cold else physical.index(tag)
            if old in row:
                target = old
            else:
                free = [x for x in row if physical[x] is None]
                target = free[0] if free else min(row, key=stamp.__getitem__)
                if not cold or not free:
                    if cold:
                        i = next((i for i,x in enumerate(side) if physical[x] is None), cursor)
                        cursor = (i+1) % 4
                    else:
                        i = side.index(old)
                    way = row.index(target)
                    row[way], side[i] = side[i], target
                    target = row[way]
            if cold:
                physical[target] = tag if publish else None
            if not cold or publish:
                stamp[target] = clock
            self.assertEqual(cache.access(tag, publish), int(cold))
            self.assertEqual([physical[x] for x in side], cache.side)
            self.assertEqual([[physical[x] for x in r] for r in rows], cache.rows)
            self.assertEqual(sorted(sum(rows, []) + side), list(range(48)))

    def test_retain_can_win_or_lose(self):
        for seq, expected in [([0,1,2,3,1], (5,4)),
                              ([0,1,2,3,2], (4,5))]:
            pair = tuple(v.Cache([0,1,2,3], lambda _:0, policy=p, slots=2)
                         .simulate(seq, 0)[1]['misses'] for p in ('ordinary','retain'))
            self.assertEqual(pair, expected)

    def test_paired_reset(self):
        rng = random.Random(35140)
        pcs = list(range(128))
        seq = list(range(128)) + [rng.randrange(128) for _ in range(4096)]
        for interval in (0, 500):
            out = v.compare(pcs, seq, interval)
            self.assertEqual(out['whole_cache_resets'], 8 if interval else 0)
            for name, row in out['totals'].items():
                self.assertGreaterEqual(row['misses'], 128)
            self.assertEqual(out['deltas']['mixed2_side8']['mixed2_idle8'][1], 0)

    def test_malformed_stream(self):
        for s in ([], [1,0], [0,2], [0,0]):
            with self.assertRaises(ValueError):
                v.trial([0,2], array('I',s), 'synthetic')

    def test_refusal_precedes_invocation(self):
        with patch.object(v.tb, 'invoke', side_effect=AssertionError('unexpected invocation')):
            with self.assertRaises(ValueError):
                v.collect(Path(__file__), Path('.'))

    def test_report_if_present(self):
        path = Path(__file__).with_name('result.json')
        if not path.exists():
            self.skipTest('no retained result')
        report = json.loads(path.read_text())
        self.assertEqual(report['inputs'], v.tb.PINS)
        self.assertEqual(report['paired_sha256'], v.SEAL)
        self.assertEqual(report['recorder_sha256'], v.paired.RECORDER_SHA)
        self.assertEqual(len(report['trials']), 3)
        for t in report['trials']:
            self.assertEqual((t['tb_starts'],t['distinct']), (713078,4113))
            for key, n in [('cold', 0), ('synthetic_reset_65536',10)]:
                case = t[key]
                self.assertEqual(case['whole_cache_resets'], n)
                counts = case['totals']
                self.assertEqual(set(counts), set(v.MODELS))
                for label, totals in counts.items():
                    self.assertTrue(t['distinct'] <= totals['misses'] <= t['tb_starts'])
                    self.assertEqual(totals['misses']+totals['side_hits'], totals['primary_misses'])
                    self.assertTrue(t['tb_starts'] <= totals['primary_tag_checks'] <=
                                    t['tb_starts']*v.MODELS[label][1])
                    if label == 'mixed2_side8':
                        self.assertTrue(totals['misses']*8 + totals['side_hits'] <=
                                        totals['side_tag_checks'] <= 8*totals['primary_misses'])
                    else:
                        self.assertEqual(totals['side_tag_checks'], 0)
                for k, row in case['deltas'].items():
                    for x, (s,l,net,d) in row.items():
                        self.assertEqual(net,s-l)
                        self.assertEqual(net,counts[x]['misses']-counts[k]['misses'])
                        self.assertEqual(d,counts[k]['primary_tag_checks']+counts[k]['side_tag_checks']
                                         -counts[x]['primary_tag_checks'])
                self.assertEqual(case['deltas']['mixed2_side8']['mixed2_idle8'][:2],
                                 [counts['mixed2_side8']['side_hits'],0])


if __name__ == '__main__':
    unittest.main()
