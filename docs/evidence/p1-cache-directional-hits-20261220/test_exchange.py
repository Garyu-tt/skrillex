# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic controls plus sealed old aggregates. No trace logger or guest."""
from collections import OrderedDict
from itertools import product
import os
from pathlib import Path
import random
import unittest

import exchange as x


def stock(pc):
    return (pc >> 1) ^ (pc >> 7)


def page_xor(pc):
    return stock(pc) ^ (pc >> 12) ^ (pc >> 23)


class TwoWay:
    """PC tags only. Mirror select, clear, and touch on a successful access."""
    def __init__(self, index):
        self.slot = [None]*x.SLOTS
        self.victim = bytearray(x.SLOTS//2)
        self.index = index

    def access(self, pc, *, success=True, publish=True):
        row = self.index(pc) % x.SLOTS % len(self.victim)
        base = 2*row
        for way in range(2):
            if self.slot[base+way] == pc:
                if success:
                    self.victim[row] = way ^ 1
                return 0
        if self.slot[base] is None:
            way = 0
        elif self.slot[base+1] is None:
            way = 1
        else:
            way = self.victim[row] & 1
        self.slot[base+way] = None
        if success and publish:
            self.slot[base+way] = pc
            self.victim[row] = way ^ 1
        return 1


def lru(pcs, index, ways):
    sets = [OrderedDict() for _ in range(x.SLOTS//ways)]
    flags = []
    for p in pcs:
        row = sets[index(p) % len(sets)]
        if p in row:
            row.move_to_end(p)
            flags.append(0)
        else:
            if len(row) == ways:
                row.popitem(last=False)
            row[p] = None
            flags.append(1)
    return flags


def exact(a, b):
    assert len(a) == len(b)
    return sum(i > j for i, j in zip(a, b)), sum(i < j for i, j in zip(a, b))


def measure(pcs):
    fa = lru(pcs, stock, x.SLOTS)
    flags = []
    counts = []
    for index in (stock, page_xor):
        cache = TwoWay(index)
        misses = [cache.access(pc) for pc in pcs]
        assert misses == lru(pcs, index, 2)
        flags.append(misses)
        counts.append([sum(misses), *exact(misses, fa)])
    args = (len(pcs), len(set(pcs)), sum(fa), *counts)
    report = x.compare(*args)
    measured = exact(*flags)
    for count, label in zip(measured, ('saved', 'lost')):
        lo, hi = report[label]
        assert lo <= count <= hi
    assert measured[0]-measured[1] == report['net_saved']
    return args, measured


class Exchange(unittest.TestCase):
    def test_every_small_binary_outcome(self):
        for size in range(7):
            groups = {}
            rows = list(product((0, 1), repeat=size))
            for a, b in product(rows, repeat=2):
                groups.setdefault((sum(a), sum(b)), set()).add(exact(a, b))
            for (s, t), pairs in groups.items():
                saved, lost = x.bounds(size, s, t)
                expected = set(zip(range(saved[0], saved[1]+1), range(lost[0], lost[1]+1)))
                self.assertEqual(expected, pairs)

    def test_victim_and_no_publication(self):
        cache = TwoWay(lambda pc: 0)
        for pc in (1, 2, 1, 3):
            cache.access(pc)
        self.assertEqual(cache.slot[:2], [1, 3])
        self.assertEqual(cache.victim[0], 0)
        self.assertEqual(cache.access(1, success=False), 0)
        self.assertEqual(cache.victim[0], 0)
        self.assertEqual(cache.access(4, publish=False), 1)
        self.assertEqual(cache.slot[:2], [None, 3])
        self.assertEqual(cache.victim[0], 0)
        self.assertEqual(cache.access(5), 1)
        self.assertEqual(cache.slot[:2], [5, 3])
        self.assertEqual(cache.victim[0], 1)
        cache.slot[0] = None
        self.assertEqual(cache.access(6), 1)
        self.assertEqual(cache.slot[:2], [6, 3])

    def test_identical_margins_different_exchange(self):
        # Both maps have exactly the first-seen tag order A B C A D E F D.
        a = [0x100000, 0x100001, 0x100c30, 0x100000, 0x100010, 0x100011, 0x100020, 0x100010]
        b = [0x100000, 0x100001, 0x100618, 0x100000, 0x100010, 0x100011, 0x100a38, 0x100010]
        margins1, exchange1 = measure(a)
        margins2, exchange2 = measure(b)
        self.assertEqual(margins1, margins2)
        self.assertEqual(margins1, (8, 6, 6, [7, 1, 0], [7, 1, 0]))
        self.assertEqual((exchange1, exchange2), ((0, 0), (1, 1)))

    def test_randomized_control_across_capacity(self):
        rng = random.Random(7)
        tags = rng.sample(range(1 << 44), 2600)
        stream = tags + rng.choices(tags, k=12000)
        args, measured = measure(stream)
        self.assertGreater(args[2], args[1])
        self.assertGreater(min(measured), 0)
        for stride in (2, 5, 13):
            measure(stream[::stride])

    def test_reject_inconsistent(self):
        for row in ([7, 2, 0], [7, 4, 3], [7, True, 0], [5, 0, 1]):
            with self.assertRaises(ValueError):
                x.compare(8, 6, 6, [7, 1, 0], row)
        with self.assertRaises(ValueError):
            x.bounds(2, 3, 0)

    def test_three_sealed_trials(self):
        source = Path(os.environ.get('XORG_TB_RESULT', x.DEFAULT))
        raw = source.read_bytes()
        with self.assertRaises(ValueError):
            x.analyze(raw+b' ')
        rows = x.analyze(raw)['trials']
        self.assertEqual([(t['fa_hits'], t['fa_repeat_misses']) for t in rows], [(708924, 41)]*3)
        self.assertEqual([(t['page_xor_2']['saved'], t['page_xor_2']['lost'],
                           t['page_xor_2']['net_saved']) for t in rows],
                         [([4, 1970], [5105, 7071], -5101),
                          ([672, 1939], [3, 1270], 669),
                          ([2097, 3212], [5, 1120], 2092)])


if __name__ == '__main__':
    unittest.main()
