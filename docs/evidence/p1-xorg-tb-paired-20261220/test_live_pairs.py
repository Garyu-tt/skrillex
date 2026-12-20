# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the retained counts and one-pass model without a guest or QEMU."""
import json
from pathlib import Path
import random
import unittest
from unittest.mock import Mock, patch

import live_pairs as p

RESULT = Path(__file__).resolve().with_name('result.json')
RESULT_SHA = 'a3a0c629e396dd8045b73350fa0bd2fe8982e78ef36cc7d7b7bd8d2c2321c388'


class SingleUse:
    def __init__(self, iterable):
        self.items = iterable

    def __iter__(self):
        if self.items is None:
            raise RuntimeError('second pass')
        items, self.items = self.items, None
        return iter(items)


class Live(unittest.TestCase):
    def compare_reference(self, pcs, order):
        # The previous study uses independent OrderedDict LRU for each model.
        out = p.count(pcs, SingleUse(order))
        ref = p.tb.lru
        stock = ref(order, pcs, 1536, 2, p.tb.original)
        fa = ref(order, pcs, 1536, 1536, p.tb.original)
        self.assertEqual((out['stock_misses'], out['fa_misses']), (sum(stock), sum(fa)))
        for key in p.bounds.ALTERNATIVES:
            other = ref(order, pcs, 1536, 2, p.INDEX[key])
            triples = list(zip(fa, stock, other))
            expected = [triples.count((f, s, a)) for f in (0, 1)
                        for s in (0, 1) for a in (0, 1)]
            row = out[key]
            self.assertEqual(row['joint'], expected)
            self.assertEqual(row['candidate_misses'], sum(other))
            self.assertEqual(row['saved'], sum(b > a for b, a in zip(stock, other)))
            self.assertEqual(row['lost'], sum(a > b for b, a in zip(stock, other)))
            self.assertEqual(row['net_saved'], sum(stock)-sum(other))
        return out

    def test_synthetic_exchange(self):
        order = [0, 1, 2, 0, 3, 4, 5, 3]
        pcs = [0x100000, 0x100001, 0x100618, 0x100010, 0x100011, 0x100a38]
        out = self.compare_reference(pcs, order)
        self.assertEqual(out['page_xor_2']['joint'], [0, 1, 1, 0, 0, 0, 0, 6])
        pcs[2], pcs[-1] = 0x100c30, 0x100020
        out = self.compare_reference(pcs, order)
        self.assertEqual(out['page_xor_2']['joint'], [1, 0, 0, 1, 0, 0, 0, 6])

    def test_eviction_and_capacity(self):
        rng = random.Random(1536)
        for size in (1, 1536, 2400):
            pcs = rng.sample(range(1 << 40), size)
            order = list(range(size)) + rng.choices(range(size), k=10000)
            row = self.compare_reference(pcs, order)
            self.assertEqual(row['fa_misses'] == size, size <= 1536)

    def test_victim(self):
        row = [None, None, 0]
        self.assertEqual([p.access(row, i) for i in [3, 8, 3, 9]], [1, 1, 0, 1])
        self.assertEqual(row, [3, 9, 0])
        row[1] = None
        self.assertEqual(p.access(row, 5), 1)
        self.assertEqual(row, [3, 5, 0])

    def test_reject_bad_stream_or_counts(self):
        for pcs, tags in [([], []), ([1], []), ([1, 1], [0, 1]), ([1], [0, 1]),
                          ([1, 2], [1, 0]), ([1, 2], [0, -1, 1])]:
            with self.assertRaises(ValueError):
                p.count(pcs, tags)
        for counts in [[0]*7, [0]*8, [-1]+[0]*6+[2], [1]+[0]*7, [0]*7+[True]]:
            with self.assertRaises(ValueError):
                p.summarize(counts, 1, 1)

    def test_refuse_missing_bubblewrap_or_changed_input(self):
        app, libs = Mock(), Mock()
        app.is_symlink.return_value = False
        app.stat.return_value.st_size = 2535552
        with patch.object(p.tb, 'invoke') as call, patch.object(p.os, 'access', return_value=False):
            with self.assertRaisesRegex(ValueError, 'missing runtime'):
                p.collect(app, libs)
            call.assert_not_called()
        with patch.object(p.tb, 'invoke') as call, patch.object(p.os, 'access', return_value=True), \
                patch.object(p.os, 'nice', return_value=19), \
                patch.object(p.os, 'sched_getaffinity', return_value={0}), \
                patch.object(p.tb, 'verify', side_effect=ValueError('bad input')):
            with self.assertRaisesRegex(ValueError, 'bad input'):
                p.collect(app, libs)
            call.assert_not_called()

    def test_sealed_result(self):
        raw = RESULT.read_bytes()
        self.assertEqual(p.tb.sha(raw), RESULT_SHA)
        data = json.loads(raw)
        self.assertEqual((data['recorder_sha256'], data['bounds_sha256'], data['inputs']),
                         (p.RECORDER_SHA, p.BOUNDS_SHA, p.tb.PINS))
        self.assertEqual([data[k] for k in ('exit', 'stdout_bytes', 'stderr_bytes',
                          'linked_dsos_except_loader_and_vdso', 'slots', 'ways')], [0, 0, 6666, 33, 1536, 2])
        rows = data['trials']
        self.assertEqual(len(rows), 3)
        previous = p.RECORDER.with_name('result.json').read_bytes()
        self.assertEqual(p.tb.sha(previous), p.bounds.SOURCE)
        old = json.loads(previous)['trials']
        for field in ('pc_sha256', 'tag_order_sha256'):
            self.assertEqual(len({t[field] for t in old+rows}), 6)
        self.assertEqual([(t['page_xor_2']['saved'], t['page_xor_2']['lost']) for t in rows],
                         [(1597, 1607), (1087, 803), (1474, 916)])
        for t in rows:
            self.assertEqual((t['tb_starts'], t['distinct'], t['fa_misses']), (713078, 4113, 4154))
            for key in p.bounds.ALTERNATIVES:
                row = t[key]
                c = row['joint']
                self.assertEqual(sum(c[4:]), t['fa_misses'])
                self.assertEqual(sum(c[2:4]+c[6:]), t['stock_misses'])
                self.assertEqual(t['stock_misses']-row['candidate_misses'], row['net_saved'])
                self.assertEqual(p.summarize(c, t['tb_starts'], t['distinct']), row)


if __name__ == '__main__':
    unittest.main()
