#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bound directional miss changes from the sealed Xorg TB marginal counts."""
import argparse
import hashlib
import json
from pathlib import Path

SOURCE = '0140543f901f9bbb342a0fff2e5fbdef58933fc8e3cc440fcc0d87c3109403cd'
DEFAULT = Path(__file__).resolve().parent.parent/'p1-native12-xorg-tb-20261220'/'result.json'
ALTERNATIVES = ('page_xor_2', 'mixed_2', 'fold10_2')
SLOTS = 1536


def require(test, name):
    if not test:
        raise ValueError(name)


def bounds(n, stock, other):
    """Stock misses saved and stock hits lost, given only two miss counts."""
    require(all(type(x) is int for x in (n, stock, other))
            and 0 <= stock <= n and 0 <= other <= n, 'invalid marginal')
    return ([max(0, stock-other), min(stock, n-other)],
            [max(0, other-stock), min(other, n-stock)])


def compare(total, cold, fa, before, after):
    """Split by FA outcome. Ignore first references, which miss in both models."""
    require(all(type(x) is int for x in (total, cold, fa)) and 0 <= cold <= fa <= total,
            'invalid FA partition')
    repeat = fa-cold

    def stratum_misses(counts):
        misses, on_hit, hits_on_miss = counts
        require(all(type(x) is int for x in counts) and
                0 <= on_hit <= total-fa and 0 <= hits_on_miss <= repeat and
                misses == fa+on_hit-hits_on_miss, 'inconsistent miss counts')
        return on_hit, repeat-hits_on_miss

    s, t = stratum_misses(before)
    a, b = stratum_misses(after)
    h = bounds(total-fa, s, a)
    m = bounds(repeat, t, b)
    saved, lost = [[x+y for x, y in zip(l, r)] for l, r in zip(h, m)]
    net = before[0]-after[0]
    require(all(x-y == net for x, y in zip(saved, lost)), 'inconsistent endpoints')
    return {'saved': saved, 'lost': lost, 'net_saved': net,
            'fa_hit': {'saved': h[0], 'lost': h[1]},
            'fa_repeat_miss': {'saved': m[0], 'lost': m[1]}}


def analyze(raw):
    require(hashlib.sha256(raw).hexdigest() == SOURCE, 'wrong aggregate input')
    data = json.loads(raw)
    trials = data['trials']
    require(data['slots'] == SLOTS and data['model_columns'] ==
            ['misses', 'set_miss_fa_hit', 'set_hit_fa_miss'], 'wrong model')
    require(len(trials) == 3 and all(len({t[key] for t in trials}) == 3
            for key in ('pc_sha256', 'tag_order_sha256')), 'trace identity')
    result = []
    for i, t in enumerate(trials, 1):
        total, cold = t['tb_starts'], t['working']['distinct']
        fa = t['fully_associative_misses'][str(SLOTS)]
        models = t['models']
        row = dict(trial=i, pc_sha256=t['pc_sha256'], first_references=cold,
                   fa_hits=total-fa, fa_repeat_misses=fa-cold)
        for key in ALTERNATIVES:
            row[key] = compare(total, cold, fa, models['stock_2'], models[key])
        result.append(row)
    return dict(scope='QEMU TB aggregates only, inclusive count bounds per trial',
                source_sha256=SOURCE, slots=SLOTS, ways=2, reference='stock_2', trials=result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', nargs='?', default=DEFAULT, type=Path)
    path = parser.parse_args().source
    require(path.is_file() and path.stat().st_size <= 16384, 'input size')
    print(json.dumps(analyze(path.read_bytes()), indent=2))


if __name__ == '__main__':
    main()
