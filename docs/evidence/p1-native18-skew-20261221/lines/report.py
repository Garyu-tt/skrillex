#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-check per-step sync ranges against the original workload and end marker."""
from hashlib import sha256
import json
from pathlib import Path
import re

PUBLISHED = 'bf86a3d4d0406a1e8f261c956b705399e80607625983bf7f06373cf2b0c07ab6'
CASES = ('stock_conflict', 'same_pc_versions', 'mixed_conflict', 'control')
PATHS = ('prefix', 'full')
PROFILES = ('original', 'reverse')


def need(ok):
    if not ok:
        raise ValueError('inconsistent workload or sync ranges')


def text(name):
    data = Path(name).read_bytes()
    need(0 < len(data) < 1_000_000 and data.endswith(b'\n'))
    return data.decode('ascii')


def lines(n):
    return (n + 63) // 64


def check_profile(profile, expected):
    base = text(profile + '-baseline.stdout')
    need(base == text(profile + '-ranges.stdout'))
    for token in ('NX-rejected-prefix', 'alias-A-commit-retry', 'data-fault-after-lookup',
                  'overflow-regeneration', 'host-emitter-failure', 'host-invocation-failure',
                  'lease, replacement reset', 'Dense observer: exact-fit'):
        need(any(token in row and 'PASS' in row for row in base.splitlines()))
    observed = [json.loads(row) for row in base.splitlines() if row.startswith('{')]
    need(observed == [dict(expected[p][c], case=c, path=p) for p in PATHS for c in CASES])
    rows = text(profile + '-ranges.stderr').splitlines()
    need(len(rows) == 1088 + 5)
    need(rows[0] == 'bounds 24656 389 389')
    m = re.fullmatch(r'fallback (\d+) (\d+) (\d+)', rows[1])
    need(m)
    fallback, dl, il = map(int, m.groups())
    need(0 < fallback <= 4096 and not fallback % 4 and dl == il == lines(fallback))
    m = re.fullmatch(r'prior (\d+) (\d+) (\d+) (\d+)', rows[2])
    need(m)
    before = list(map(int, m.groups()))
    need(rows[-1] + '\n' == text(profile + '-baseline.stderr'))
    need(rows[-2].startswith('sync-ranges '))
    fields = rows[-2].split()[1:]
    meta = {k:int(v) for key in fields for k,v in [key.split('=')]}
    need(len(fields) == len(meta) and meta['version'] == 1 and meta['dline'] == meta['iline'] == 64)
    need(meta['invalid'] == meta['saturated'] == 0 and meta['pe_calls'] == 1)
    need(meta['pe_bytes'] == fallback and meta['large_calls'] == 5 and meta['large_bytes'] == 5*4112)
    need(rows[-1] == f"native replay total syncs={meta['calls']}")
    steps = iter(rows[3:-2])
    data, summary = {}, {}
    for full, path in enumerate(PATHS):
        for case in CASES:
            k = path, case
            row = expected[path][case]
            count = 160 if case == 'stock_conflict' else 128
            need(row['calls'] == count and row['hits'] + row['misses'] == count)
            peaks, sizes, fetch = {}, [], 0
            for index in range(count):
                fields = next(steps).split()
                need(len(fields) == 9 and fields[:4] == ['step', case, str(full), str(index)])
                slot, size, dl, il, span = map(int, fields[4:])
                need(0 <= slot <= 1536 and 0 <= size <= 4096 and size % 4 == 0)
                need(bool(slot) == bool(size) and dl == il == lines(size) and span > 0)
                if slot:
                    peaks[slot] = max(peaks.get(slot, 0), size)
                sizes.append(size)
                fetch += span
            n = sum(bool(x) for x in sizes)
            b = sum(sizes)
            line_visits = sum(map(lines, sizes))
            distinct = sum(map(lines, peaks.values()))
            need(n == row['syncs'] == row['emissions'] == row['misses'])
            need(fetch == row['execute_bytes'])
            need(0 < distinct <= line_visits and sum(peaks.values()) <= b)
            data[k] = sizes
            summary[k] = dict(syncs=n, bytes=b, lines=line_visits, slots=len(peaks),
                              distinct_bytes=sum(peaks.values()), distinct_lines=distinct,
                              revisits=line_visits-distinct)
    need(next(steps, None) is None)
    for i, key in enumerate(('calls','bytes','d_lines','i_lines')):
        need(before[i] + sum(x[('syncs','bytes','lines','lines')[i]] for x in summary.values()) == meta[key])
    return data, summary, fallback


def bucket(samples):
    return [len(samples), sum(samples), sum(map(lines, samples))]


def pair(a, b):
    need(len(a) == len(b) > 0)
    need(all(x == y for x,y in zip(a,b) if x and y))
    shared = [x for x,y in zip(a,b) if x and y]
    saved = [x for x,y in zip(a,b) if x and not y]
    lost = [y for x,y in zip(a,b) if y and not x]
    return dict(common=bucket(shared), saved=bucket(saved), lost=bucket(lost))


def report():
    raw = Path('result.json').read_bytes()
    need(sha256(raw).hexdigest() == PUBLISHED)
    source = json.loads(raw)
    runs = [check_profile(p, source['configurations'][p]['cases']) for p in PROFILES]
    need(runs[0][2] == runs[1][2])
    out = {}
    for p in PATHS:
        out[p] = {}
        for case in CASES:
            k = p, case
            delta = pair(runs[0][0][k], runs[1][0][k])
            out[p][case] = dict(original=runs[0][1][k], reverse=runs[1][1][k], paired=delta)
    return dict(commit=source['commit'], previous_sha256=PUBLISHED,
                workload_calls_per_configuration=1088, geometry_bytes=64, synthetic=True,
                emulator='qemu-aarch64 cortex-a57', timing=False,
                controls=dict(boundaries=[6,24656,389], fallback=bucket([runs[0][2]])),
                paired_columns=['syncs','bytes','lines_per_cache'], intervals=out)


if __name__ == '__main__':
    print(json.dumps(report(), indent=2, sort_keys=True))
