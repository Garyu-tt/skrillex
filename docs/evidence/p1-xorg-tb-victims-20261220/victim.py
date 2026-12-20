#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fixed-budget Xorg help model. Keep only aggregated outcomes and digests."""
import argparse
from array import array
from hashlib import sha256
import importlib.util
import json
import os
from pathlib import Path
import sys


def require(ok, text):
    if not ok:
        raise ValueError(text)


EVIDENCE = Path(os.environ.get('SKR_EVIDENCE', Path(__file__).resolve().parent.parent))
REC = EVIDENCE/'p1-xorg-tb-paired-20261220/live_pairs.py'
SEAL = '0df9ebc412dda3682a59d7f78037ed14330b80965b6b2df7bb0daf0cf885edb7'
require(REC.is_file() and not REC.is_symlink() and sha256(REC.read_bytes()).hexdigest() == SEAL,
        'changed or missing recorder')
spec = importlib.util.spec_from_file_location('paired', REC)
paired = importlib.util.module_from_spec(spec)
spec.loader.exec_module(paired)  # checks the original TB recorder and bounds module
tb = paired.tb
SLOTS = tb.SLOTS
require(SLOTS == 1536, 'slot budget')


class Cache:
    """Logical tag slots in physical search order. None marks a vacant slot."""
    def __init__(self, pcs, mix=tb.mixed, ways=2, policy='ordinary', slots=SLOTS, reserve=8):
        require(ways in (2, 4) and slots >= ways and slots % ways == 0, 'geometry')
        require(policy in ('ordinary', 'side', 'idle', 'retain'), 'policy')
        require(policy == 'ordinary' or ways == 2, 'two ways required')
        sets = slots // ways
        carve = policy in ('side', 'idle')
        require(not carve or (reserve > 0 and sets % reserve == 0), 'carve')
        self.rows = []
        self.age = []
        for i in range(sets):
            width = ways - int(carve and (i+1) % (sets//reserve) == 0)
            self.rows.append([None] * width)
            self.age.append(list(range(width)))  # oldest at index zero
        self.route = [mix(pc) % sets for pc in pcs]
        self.side = [None]*reserve if policy == 'side' else []
        self.retain = policy == 'retain'
        self.cursor = 0
        self.main_checks = self.main_misses = self.side_checks = self.hits = 0
        self.displacements = self.retained = self.flushes = 0
        self.unusable = reserve if policy == 'idle' else 0
        require(sum(map(len, self.rows)) + len(self.side) + self.unusable == slots, 'capacity')

    def invalidate(self, tag):
        # No stale duplicate may survive a tag invalidation in either tier.
        row = self.rows[self.route[tag]]
        if tag in row:
            row[row.index(tag)] = None
        if tag in self.side:
            self.side[self.side.index(tag)] = None

    def reset(self):
        for row, age in zip(self.rows, self.age):
            row[:] = [None]*len(row)
            age[:] = range(len(row))
        self.side[:] = [None]*len(self.side)
        self.cursor = 0
        self.flushes += 1

    def access(self, tag, publish=True):
        """One ordered search per TB. Return one for a miss in all usable tiers."""
        s = self.route[tag]
        row, age = self.rows[s], self.age[s]
        try:
            way = row.index(tag)
        except ValueError:
            pass
        else:
            self.main_checks += way + 1
            if way != age[-1]:
                age.remove(way)
                age.append(way)
            return 0
        self.main_misses += 1
        self.main_checks += len(row)
        full = None not in row
        way = age[0] if full else row.index(None)
        outgoing = row[way]
        miss = 1
        if self.side:
            if tag in self.side:
                i = self.side.index(tag)
                self.side_checks += i + 1
                self.hits += 1
                # Exchange logical slot IDs. Code stays at its original address.
                self.side[i] = outgoing
                miss = 0
            else:
                self.side_checks += len(self.side)
                if full:
                    i = self.side.index(None) if None in self.side else self.cursor
                    self.cursor = (i+1) % len(self.side)
                    self.side[i] = outgoing
                    self.displacements += 1
        # A failed publication leaves the selected output slot invalid.
        if miss and not publish:
            row[way] = None
            return 1
        row[way] = tag
        if full and self.retain:
            self.retained += 1
        else:
            age.remove(way)
            age.append(way)
        return miss

    def simulate(self, order, interval):
        flags = bytearray(len(order))
        access = self.access
        for i, tag in enumerate(order):
            if interval and i and i % interval == 0:
                self.reset()
            flags[i] = access(tag)
        miss = sum(flags)
        require(miss + self.hits == self.main_misses, 'two-tier accounting')
        return flags, dict(misses=miss, primary_tag_checks=self.main_checks,
                           primary_misses=self.main_misses, side_tag_checks=self.side_checks,
                           side_hits=self.hits, demotions_on_miss=self.displacements,
                           retained_lru_on_miss=self.retained)


# All four ordinary policies remain full 1536-slot controls.
MODELS = {
    'stock2': (tb.original, 2, 'ordinary'), 'stock4': (tb.original, 4, 'ordinary'),
    'mixed2': (tb.mixed, 2, 'ordinary'), 'mixed4': (tb.mixed, 4, 'ordinary'),
    'mixed2_idle8': (tb.mixed, 2, 'idle'),
    'mixed2_side8': (tb.mixed, 2, 'side'),
    'mixed2_retain': (tb.mixed, 2, 'retain'),
}


def compare(pcs, order, interval):
    flags, totals = {}, {}
    for key, args in MODELS.items():
        cache = Cache(pcs, *args)
        flags[key], totals[key] = cache.simulate(order, interval)
        require(cache.flushes == ((len(order)-1)//interval if interval else 0), 'resets')
        require(totals[key]['misses'] >= len(pcs), 'lost cold reference')
    deltas = {}
    for cand in ('mixed2_side8', 'mixed2_retain'):
        relative = {}
        for ref in ('stock2', 'stock4', 'mixed2', 'mixed4', 'mixed2_idle8'):
            a, b = totals[ref], totals[cand]
            # Every jointly missed access cancels. Direction still matters.
            both = sum(map(int.__and__, flags[ref], flags[cand]))
            saved, lost = a['misses']-both, b['misses']-both
            delta = b['primary_tag_checks'] + b['side_tag_checks'] - a['primary_tag_checks']
            relative[ref] = [saved, lost, saved-lost, delta]
        deltas[cand] = relative
    require(deltas['mixed2_side8']['mixed2_idle8'][1] == 0, 'primary divergence')
    require(deltas['mixed2_side8']['mixed2_idle8'][0] ==
            totals['mixed2_side8']['side_hits'], 'miss attribution')
    return dict(whole_cache_resets=cache.flushes, totals=totals, deltas=deltas)


def trial(pcs, order, digest):
    require(pcs and len(set(pcs)) == len(pcs) and len(order) > 0, 'bad PC table')
    n = 0
    for tag in order:
        require(0 <= tag <= n and tag < len(pcs), 'bad first-seen order')
        n += tag == n
    require(n == len(pcs), 'unused PC')
    return dict(pc_sha256=digest, tag_order_sha256=tb.sha(order.tobytes()),
                tb_starts=len(order), distinct=n, cold=compare(pcs, order, 0),
                synthetic_reset_65536=compare(pcs, order, 65536))


def collect(app, libs):
    require(sys.byteorder == 'little' and array('I').itemsize == 4, 'little-endian u32')
    require(app.is_file() and not app.is_symlink() and app.stat().st_size == 2535552,
            'unexpected Xorg')
    require(all(os.access(f, os.X_OK) for f in (tb.BWRAP, tb.QEMU)), 'missing runtime')
    require(len(os.sched_getaffinity(0)) == 1 and os.nice(0) == 19, 'one CPU at nice 19')
    app, libs = app.resolve(strict=True), libs.resolve(strict=True)
    tb.verify(app, libs)
    # Loader-only check. Exactly three executions of Xorg, all traced.
    loaded = tb.invoke(app, libs, 'list')
    trials = [trial(*tb.invoke(app, libs, 'trace')) for _ in range(3)]
    tb.verify(app, libs)
    return dict(scope='QEMU TB model only', paired_sha256=SEAL, recorder_sha256=paired.RECORDER_SHA,
                inputs=tb.PINS, linked_dsos_except_loader_and_vdso=loaded,
                exit=0, stdout_bytes=0, stderr_bytes=6666, slots=SLOTS,
                delta_columns=['saved', 'lost', 'net_saved', 'extra_tag_checks'], trials=trials)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('xorg', type=Path)
    p.add_argument('libs', type=Path)
    args = p.parse_args()
    os.nice(19-os.nice(0))
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    print(json.dumps(collect(args.xorg, args.libs), indent=2))
