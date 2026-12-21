#!/usr/bin/env python3
"""Compare archived G10 and G11 console prefixes. No serial data or live inputs."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import types

HERE = Path(__file__).resolve().parent
BASE = HERE.parent/'p1-g10-idle-20261221'/'measure.py'
PIN = '60820ddaafc989dd17b4c326376da2e3a37008468f85d83365b111e7bc7c96e8'
MAP = '7b739b3017a687a719ae89ad5d43974d97e5d99fedaf0ed85015faa66eb54b50'
LOW, HIGH = 0xffffffff81453cb0, 0xffffffff81453db0
CUTS = {
    'g10': (
        (273, 1260675, 'dbe67c8ccc11df2f184a942959830f13f7cc3c210e358735889d33e19418da05'),
        (430, 2407485, '4032026c53fd076f5dd915f8cfb90d7030be9b95934bd115b1c978023833149b'),
        (455, 2644908, 'be1a337c28f8ee90a9ef18c763aa0191b4346644c68d0fadf0f1115d7b98e28c')),
    'g11': (
        (471, 3499187, 'cb7d148d5320b3442c8cb4819ff4e81393a0c5cc29464c587fbac03872f79a9d'),
        (893, 7701637, '20db8b3eecfabb43cb41d9b612c0b184bf0b390a9ce917f285bb61f754167a60'),
        (968, 8509077, 'f71a555f887dd560c37afc2928ed40d42f85180f006b599bf9cafe857f992851')),
}
IMPORT = b'native-presenter import resource=2 texture=1 size=1280x720 format=2 flags=1'
VIEW = b'native-presenter view=hoag-virtual-v1 virtual=1280x720 flip_y=1 filter=linear-full-nearest-crop'


def need(value):
    if not value:
        raise ValueError('inconsistent console prefix')


def read(path, size, pin):
    need(path.is_file() and not path.is_symlink() and path.stat().st_size == size)
    with path.open('rb') as src:
        body = src.read(size+1)
    need(len(body) == size and sha256(body).hexdigest() == pin)
    return body


m = types.ModuleType('g10_counter_parser')
m.__file__ = str(BASE)
exec(compile(read(BASE, 8003, PIN), str(BASE), 'exec'), vars(m))


def check_map(data):
    lines = data.splitlines()
    start = b'ffffffff81453cb0 t pfn_valid'
    need(lines.count(start) == 1)
    i = lines.index(start)
    need(lines[i+1:i+2] == [b'ffffffff81453db0 t __pfx_perf_trace_alloc_vmap_area'])
    need(lines.count(b'ffffffff8226e530 t pv_native_safe_halt') == 1)


def frame(n):
    need(type(n) is int and n > 0)
    cause = {1:'reset', 2:'disable', 3:'scanout', 5:'scanout'}.get(n, 'flush')
    return (f'native-presenter frame={n} producer={n} consumer={n} resource={2 if n>2 else 0} '
            f'cursor=0 readback=0 kind={"resource" if n>2 else "clear"} cause={cause} '
            f'resource_frames={max(0,n-2)} cursor_frames=0 clear_frames={min(n,2)}').encode()


def parse(data):
    need(data.endswith(b'\n') and b'\r' not in data)
    lines = data.split(b'\n')[:-1]
    need(lines.count(VIEW) == 1 and lines.count(IMPORT) == 1)
    rows, imported, shown, count = [], None, 0, 0
    for i, line in enumerate(lines):
        if line.startswith(b'native syncs='):
            shown += 1
            hit = m.SYNC.fullmatch(line)
            need(hit and int(hit[1]) == shown*10000)
        if line.startswith(b'native-presenter import '):
            need(imported is None and line == IMPORT and count == 2)
            imported = len(rows)
        if line.startswith(b'native-presenter frame='):
            count += 1
            need(line == frame(count) and (count <= 2 or imported is not None))
        if line.startswith(b'progress '):
            need(i+2 < len(lines) and lines[i+1].startswith(b'runtime-stats ')
                 and lines[i+2].startswith(b'fixed-cache-stats '))
            row = m.sample(lines[i:i+3], shown)
            row['producer'] = count
            if rows:
                a = rows[-1]
                need(all(row[k] >= a[k] for k in m.NUMBERS)
                     and all(row[k] > a[k] for k in ('retired','calls','elapsed-ns')))
            rows.append(row)
    for name in (b'runtime-stats ', b'fixed-cache-stats '):
        need(sum(line.startswith(name) for line in lines) == len(rows))
    need(imported == 261 and len(rows) > imported and rows[imported-1]['producer'] == 1
         and rows[imported]['producer'] >= 5)
    return rows, count


def interval(rows, start, stop):
    """Samples in (start, stop]. Deltas include only paired counter endpoints."""
    need(1 <= start < stop <= len(rows))
    a, b = rows[start-1], rows[stop-1]
    values = {k:b[k]-a[k] for k in (*m.NUMBERS,'producer')}
    need(values['lookups'] > 0 and values['elapsed-ns'] > 0 and values['producer'] >= 0)
    observed = rows[start:stop]
    halted = [r for r in observed if r['status'] == 12]
    need(all(r['rip'] == m.RIP for r in halted))
    return dict(first_pair_exclusive=start, last_pair_inclusive=stop,
                samples=len(observed), halted=len(halted),
                pfn_valid_positions=sum(LOW <= r['rip'] < HIGH for r in observed),
                kernel_positions=sum(r['rip'] >= 0xffffffff80000000 for r in observed),
                delta=values)


def run(path, group):
    cuts = CUTS[group]
    raw = read(path, *cuts[-1][1:])
    prefix = {}
    for key, (pairs, size, pin) in zip(('prompt','readiness','manifests'), cuts):
        data = raw[:size]
        need(sha256(data).hexdigest() == pin)
        rows, last = parse(data)
        need(len(rows) == pairs)
        prefix[key] = dict(pairs=pairs, bytes=size, sha256=pin, last_frame=last,
                           paired_frame=rows[-1]['producer'], retired=rows[-1]['retired'])
    a, b, c = [cut[0] for cut in cuts]
    return dict(prefix=prefix, first_primary_after_pair=261,
                equal_pair_window=interval(rows,261,273),
                primary_to_prompt=interval(rows,261,a),
                prompt_to_readiness=interval(rows,a,b),
                readiness_to_manifests=interval(rows,b,c),
                primary_to_manifests=interval(rows,261,c))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for key in ('g10', 'g11', 'system-map'):
        p.add_argument('--'+key, type=Path, required=True)
    opt = p.parse_args()
    try:
        check_map(read(opt.system_map, 9161619, MAP))
        report = dict(schema='g11-console-intervals-v1', symbol_map_sha256=MAP,
                      same_workload_claimed=False, causal_attribution=False,
                      g10=run(opt.g10,'g10'), g11=run(opt.g11,'g11'))
    except (OSError, ValueError, KeyError, TypeError, IndexError):
        p.error('inconsistent or incomplete inputs')
    print(json.dumps(report, indent=2, sort_keys=True))
