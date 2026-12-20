# SPDX-License-Identifier: GPL-3.0-or-later
"""Small independent checks. No process execution or saved raw trace."""
from array import array
import io
import json
from pathlib import Path
import random
import struct
import unittest

import xorg_tb as tb


def oracle(order, pcs, slots, ways, mix):
    # Independent reference, select oldest timestamp in each set.
    seen = [{} for _ in range(slots // ways)]
    bits = []
    for step, tag in enumerate(order):
        pc = pcs[tag]
        bucket = seen[(mix(pc) % slots) % (slots // ways)]
        bits.append(int(pc not in bucket))
        if pc not in bucket and len(bucket) == ways:
            del bucket[min(bucket, key=bucket.get)]
        bucket[pc] = step
    return bytes(bits)


class TestTB(unittest.TestCase):
    def test_guest_pc_not_host_or_flags(self):
        traces = [
            f'Trace 0: 0x{host:x} [00000000/{guest:016x}/1040c0b3/00000200] \n'.encode()
            for host, guest in [(100, 7), (101, 9), (102, 7)]
        ]
        pcs, order, digest = tb.parse_trace(io.BytesIO(b''.join(traces)))
        self.assertEqual(pcs, [7, 9])
        self.assertEqual(order.tolist(), [0, 1, 0])
        self.assertEqual(digest, tb.sha(struct.pack('<QQQ', 7, 9, 7)))
        for data in (b'', traces[0] + b'unexpected', traces[0][:-1],
                     traces[0] + traces[1].replace(b'1040c0b3', b'1040c0b4')):
            with self.assertRaises(ValueError):
                tb.parse_trace(io.BytesIO(data))

    def test_exact_lru_and_set_index(self):
        random_state = random.Random(20261220)
        pcs = [random_state.randrange(1 << 47) for _ in range(50)]
        for ways in (1, 2, 4, 8, 16, 24, 48):
            for index in (tb.original, tb.fold10, tb.mixed, tb.page_xor):
                tags = [random_state.randrange(len(pcs)) for _ in range(2000)]
                self.assertEqual(tb.lru(tags, pcs, 48, ways, index), oracle(tags, pcs, 48, ways, index))
        with self.assertRaises(ValueError):
            tb.lru([0], [1], 10, 4, tb.original)

    def test_fully_associative_can_lose(self):
        # A mapping can protect index 0 while 1 and 3 evict one another.
        pcs, order = [0, 1, 3], [0, 1, 2, 0]
        self.assertEqual(list(tb.lru(order, pcs, 2, 1, lambda p: p)), [1, 1, 1, 0])
        self.assertEqual(list(tb.lru(order, pcs, 2, 2, lambda p: p)), [1, 1, 1, 1])

    def test_working_set_includes_only_full_windows(self):
        w = tb.working(array('I', [0] * 4096 + [1, 2]))
        self.assertEqual(w['windows'][4096], [1, 1, 1, 1])
        self.assertEqual((w['distinct'], w['once'], w['pcs_for_90pct']), (3, 2, 1))

    def test_published_results(self):
        r = json.loads(Path(__file__).with_name('result.json').read_text())
        self.assertEqual(r['sha256'], tb.PINS)
        self.assertEqual([r[k] for k in ('exit', 'stdout_bytes', 'stderr_bytes')], [0, 0, 6666])
        self.assertEqual(len(r['trials']), 3)
        for trial in r['trials']:
            fa = list(trial['fully_associative_misses'].values())
            n = trial['working']['distinct']
            self.assertEqual(fa, sorted(fa, reverse=True))
            self.assertEqual(fa[-1], n)
            for total, set_only, fa_only in trial['models'].values():
                self.assertGreaterEqual(total, n)
                self.assertEqual(total - set_only + fa_only, trial['fully_associative_misses']['1536'])


if __name__ == '__main__':
    unittest.main()
