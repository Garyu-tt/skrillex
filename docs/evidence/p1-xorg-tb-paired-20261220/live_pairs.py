#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One model pass per fresh Xorg help trace. Store only counts and digests."""
import argparse
from array import array
from collections import OrderedDict
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import sys

EVIDENCE = Path(os.environ.get('SKR_EVIDENCE', Path(__file__).resolve().parent.parent))
RECORDER = EVIDENCE/'p1-native12-xorg-tb-20261220/xorg_tb.py'
BOUNDS = EVIDENCE/'p1-cache-directional-hits-20261220/exchange.py'
RECORDER_SHA = '857159f401c216b8c0914456b073b74a6426093f2781e17965ee4c72ca7c84eb'
BOUNDS_SHA = '48572bdb11af29f07f9c325c02e3a93dcfb3302a79d439d66b95862674d7c6da'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def load(path, digest):
    require(path.is_file() and not path.is_symlink() and
            hashlib.sha256(path.read_bytes()).hexdigest() == digest, 'changed '+path.name)
    spec = importlib.util.spec_from_file_location(path.stem, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


tb = load(RECORDER, RECORDER_SHA)
bounds = load(BOUNDS, BOUNDS_SHA)
require(tb.SLOTS == bounds.SLOTS == 1536, 'geometry')
INDEX = {'stock_2': tb.original, 'page_xor_2': tb.page_xor,
         'mixed_2': tb.mixed, 'fold10_2': tb.fold10}
require(list(INDEX)[1:] == list(bounds.ALTERNATIVES), 'comparison set')


def rows(pcs, index):
    # Two tag slots and one victim bit. A cleared entry has no tag.
    table = [[None, None, 0] for _ in range(tb.SLOTS//2)]
    return [table[index(pc) % tb.SLOTS % len(table)] for pc in pcs]


def access(row, tag):
    """Assume every access executes and every miss publishes a cacheable block."""
    if row[0] == tag:
        row[2] = 1
        return 0
    if row[1] == tag:
        row[2] = 0
        return 0
    way = 0 if row[0] is None else 1 if row[1] is None else row[2]
    row[way] = tag
    row[2] = way ^ 1
    return 1


def summarize(joint, total, cold):
    # Cell index = 4*FA_miss + 2*stock_miss + alternative_miss.
    require(len(joint) == 8 and all(type(i) is int and i >= 0 for i in joint)
            and sum(joint) == total and joint[7] >= cold, 'invalid joint counts')
    hh, hl, hs, hm, mh, ml, ms, mm = joint
    fa = mh+ml+ms+mm
    before = [hs+hm+ms+mm, hs+hm, mh+ml]
    after = [hl+hm+ml+mm, hl+hm, mh+ms]
    interval = bounds.compare(total, cold, fa, before, after)
    saved, lost = hs+ms, hl+ml
    for part, s, l in [(interval, saved, lost), (interval['fa_hit'], hs, hl),
                       (interval['fa_repeat_miss'], ms, ml)]:
        require(part['saved'][0] <= s <= part['saved'][1] and
                part['lost'][0] <= l <= part['lost'][1], 'outside directional bounds')
    require(saved-lost == interval['net_saved'] and
            hh+mh+saved+lost+hm+mm == total, 'accounting')
    return dict(joint=joint, saved=saved, lost=lost, net_saved=saved-lost,
                saved_bounds=interval['saved'], lost_bounds=interval['lost'],
                candidate_misses=after[0])


def count(pcs, order):
    """Consume the recorder's first-seen tag order once across all five models."""
    require(pcs and len(pcs) == len(set(pcs)), 'invalid PC table')
    stock = rows(pcs, INDEX['stock_2'])
    alternatives = {name: ([0]*8, rows(pcs, INDEX[name])) for name in bounds.ALTERNATIVES}
    fa = OrderedDict()
    cold = total = stock_misses = fa_misses = 0
    for tag in order:
        require(0 <= tag <= cold and tag < len(pcs), 'not first-seen numbering')
        first = tag == cold
        cold += first
        total += 1
        if tag in fa:
            fa.move_to_end(tag)
            f = 0
        else:
            f = 1
            if len(fa) == tb.SLOTS:
                fa.popitem(last=False)
            fa[tag] = None
        b = access(stock[tag], tag)
        stock_misses += b
        fa_misses += f
        group = 4*f+2*b
        for counts, routed in alternatives.values():
            cell = group + access(routed[tag], tag)
            if first:
                require(cell == 7, 'first reference must miss in every cache')
            counts[cell] += 1
    require(cold == len(pcs), 'unused PC table entries')
    output = dict(tb_starts=total, distinct=cold, stock_misses=stock_misses,
                  fa_misses=fa_misses)
    for name, (counts, _) in alternatives.items():
        require(sum(counts[4:]) == fa_misses and
                sum(counts[2:4]+counts[6:]) == stock_misses, 'inconsistent baseline')
        output[name] = summarize(counts, total, cold)
    return output


def trial(pcs, order, digest):
    return dict(pc_sha256=digest, tag_order_sha256=tb.sha(order.tobytes()), **count(pcs, order))


def collect(app, libs):
    require(sys.byteorder == 'little' and array('I').itemsize == 4, 'requires little-endian u32')
    require(app.is_file() and not app.is_symlink() and app.stat().st_size == 2535552,
            'missing or wrong Xorg')
    require(all(os.access(f, os.X_OK) for f in (tb.BWRAP, tb.QEMU)), 'missing runtime')
    require(len(os.sched_getaffinity(0)) == 1 and os.nice(0) == 19, 'expected one CPU at nice 19')
    app, libs = app.resolve(strict=True), libs.resolve(strict=True)
    tb.verify(app, libs)
    # The sealed recorder requires bubblewrap isolation even for the DSO check.
    # Abort on any error. There is no unwrapped path.
    dsos = tb.invoke(app, libs, 'list')
    tb.invoke(app, libs, 'plain')
    results = [trial(*tb.invoke(app, libs, 'trace')) for _ in range(3)]
    tb.verify(app, libs)
    return dict(scope='Three independent QEMU Xorg -help traces, PC-only models',
                recorder_sha256=RECORDER_SHA, bounds_sha256=BOUNDS_SHA, inputs=tb.PINS,
                linked_dsos_except_loader_and_vdso=dsos, exit=0, stdout_bytes=0, stderr_bytes=6666,
                slots=tb.SLOTS, ways=2, joint_index='4*FA_miss + 2*stock_miss + candidate_miss',
                distinct_pc_streams=len({r['pc_sha256'] for r in results}),
                distinct_tag_orders=len({r['tag_order_sha256'] for r in results}), trials=results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('xorg', type=Path)
    parser.add_argument('libs', type=Path)
    args = parser.parse_args()
    os.nice(19-os.nice(0))
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    report = collect(args.xorg, args.libs)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
