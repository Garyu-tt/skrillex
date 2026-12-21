# SPDX-License-Identifier: GPL-3.0-or-later
import os
from pathlib import Path
import unittest

import cache_probe as probe


class ProbeTests(unittest.TestCase):
    def test_prior_experiment(self):
        # deb6b286a77fda87bdb59e627852101f438d8d2d, exact seven warm-pass totals.
        expected = {
            "aligned16": (5376, 2758, 0, 1883, 0),
            "page4K_same_offset": (7168, 2821, 7168, 1967, 0),
            "page4K_varied_offset": (3262, 2450, 2114, 1834, 0),
            "region4G_alias": (7168, 2646, 7168, 1869, 0),
            "stride2M": (7168, 2625, 7168, 2142, 0),
            "capacity3072": (19712, 19418, 21504, 20454, 21504),
        }
        cases = ("original_1536x2", "mixed_1536x2", "original_1536x4",
                 "mixed_1536x4", "lru_1536")
        for name, result in probe.report()["synthetic"].items():
            with self.subTest(pattern=name):
                self.assertEqual(tuple(result[c]["warm_misses"] for c in cases),
                                 expected[name])

    def test_hit_updates_lru(self):
        row = probe.model([1, 2, 1, 3, 1], 2, 2, probe.original, 2)
        self.assertEqual(row["first_misses"], 3)
        self.assertEqual(row["warm_misses"], 2)
        self.assertEqual(row["excess_distinct_tags"], 1)

    def test_sparse_hot_values_and_high_bits(self):
        for pc in (0, 1, 2**32, 0xFFFFFFFF81000000, probe.MASK):
            folded = 0
            for shift in range(0, 64, 10):
                folded ^= pc >> shift
            self.assertEqual(probe.fold10(pc), folded)
            for ways in (2, 4, 8):
                sets = 1536 // ways
                self.assertEqual(probe.original(pc) % sets,
                                 (probe.original(pc) % 1536) % sets)

    def test_geometry(self):
        self.assertEqual(probe.layout((1536, 4096))["total"], 8041216)
        self.assertEqual(probe.layout((1920, 3072), (32, 8192))["spare"], 22320)
        for banks in (((1920, 3072), (32, 9216)), ((1535, 4096),), ((12, 65),)):
            with self.assertRaises(ValueError):
                probe.layout(*banks)
        with self.assertRaises(ValueError):
            probe.model([1], 1536, 5, probe.original)

    def test_reject_unpinned_input(self):
        with self.assertRaisesRegex(ValueError, "pinned"):
            probe.physical(b"partial or unrelated log\n")

    @unittest.skipUnless(os.getenv("G02_LOG"), "local closed G02 log unavailable")
    def test_physical_g02(self):
        stats, pcs = probe.physical(Path(os.environ["G02_LOG"]).read_bytes())
        self.assertEqual((len(pcs), len(set(pcs))), (709, 582))
        self.assertEqual(stats["total_syncs"], 393586258)
        self.assertEqual(stats["sync_size_samples"]["above_bytes"]["4096"], 274)
        self.assertEqual(stats["full_fetches_without_lookup"], 551529187)
        for field in ("retired", "lookups", "misses", "overflow_retries"):
            self.assertEqual(sum(row[field] for row in stats["consecutive_windows"]),
                             stats["cumulative"][field])


if __name__ == "__main__":
    unittest.main()
