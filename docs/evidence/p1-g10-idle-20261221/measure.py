#!/usr/bin/env python3
"""Read only pinned local files. Output aggregate counters, no serial or log text."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[3]
SOURCE = {
    'include/skrillex/x64_run.h': 'f16be046732886b62ae1cf7fc536e6d76882db0613544a2a753c77ac1ed2a6f0',
    'tools/linux/replay_system.c': '65c6a2ba44281ef15f72bbaf1df067359c2f902d7511a8045c0c93940bf6edda',
    'tests/x64_native_fixed_cache_arena.c': 'daacdf9f9e322f6462b3188a318a4e2f3e5647d0c4f0c1e5361ec4ac4e7469df',
}
KERNEL = 'fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be'
ELF = 'f883f62f6ac4bc06f4e295f74f16fccf10eece84c249aee772b4297a70ddf390'
MAP = '7b739b3017a687a719ae89ad5d43974d97e5d99fedaf0ed85015faa66eb54b50'
LAUNCH = '7fc6b8e069c3d1e527b14923c21eabb594040efbdc3a306a52cf370a5d417e1d'
LOG = '0bc9aaa165dce8658702f13f82b0f0f67aef9d04b76e8a8b50b0212b1a0f0fa8'
PROOF = '089116471b6b1c0905b873c7e5c7a508681a9b6e03e698cc83adcbc2959ddcbc'
RIP = 0xffffffff8226e53b
CUT = (b'native-presenter frame=1659 producer=1659 consumer=1659 resource=0 cursor=5 '
       b'readback=0 kind=clear cause=disable resource_frames=1654 cursor_frames=1 clear_frames=4')
SYNC = re.compile(rb'native syncs=([1-9][0-9]*) last_size=([1-9][0-9]*)')
NUMBERS = ('retired', 'calls', 'elapsed-ns', 'lookups', 'misses', 'miss_pc', 'emit_success',
           'emitter_calls', 'native-blocks', 'cache-hits', 'overflow_retries', 'prefix_probes')


def need(ok):
    if not ok:
        raise ValueError('input or invariant mismatch')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read(path, pin, size=None):
    need(path.is_file() and not path.is_symlink() and path.stat().st_size <= 16000000)
    data = path.read_bytes()
    need(sha(data) == pin and (size is None or len(data) == size))
    return data


def locate(symbols, elf):
    need(elf[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<HH', elf, 16) == (2, 62))
    start = struct.unpack_from('<Q', elf, 32)[0]
    width, count = struct.unpack_from('<HH', elf, 54)
    need(width == 56 and 0 < count <= 64)
    offsets = []
    for i in range(count):
        kind, flags, offset, addr, _, size = struct.unpack_from('<IIQQQQ', elf, start+i*width)
        if kind == 1 and flags & 1 and addr <= RIP-2 and RIP < addr+size:
            offsets.append(offset + RIP - addr)
    need(len(offsets) == 1 and elf[offsets[0]-2:offsets[0]+1] == b'\xfb\xf4\xe9')
    label = b'ffffffff8226e530 t pv_native_safe_halt'
    rows = symbols.splitlines()
    need(rows.count(label) == 1)
    i = rows.index(label)
    need(i+1 < len(rows) and rows[i+1].startswith(b'ffffffff8226e540 '))
    return dict(symbol='pv_native_safe_halt', offset=RIP-0xffffffff8226e530,
                rip=hex(RIP), kernel_elf_offset=offsets[0], prior_instructions=['sti','hlt'])


def fields(line):
    parts = line.decode('ascii').split()[1:]
    pairs = [p.split('=', 1) for p in parts]
    need(all(len(p) == 2 for p in pairs) and len(dict(pairs)) == len(parts))
    return dict(pairs)


def sample(rows, shown):
    p, r, f = map(fields, rows)
    need(r['final'] == f['final'] == '0' and r['mode'] == 'native' and
         r['clock-valid'] == '1' and f['version'] == '2' and
         r['accounting-fault'] == r['counter-overflow'] == f['overflow'] == '0')
    need(p['rip'] == r['rip'] and r['status'] in ('6','12'))
    need(all(p[k] == r[k] == f[k] for k in ('retired','calls')))
    need(r['calls'] == r['results'] and set(r).intersection(f) == {'final','retired','calls'})
    both = {**r, **f}
    values = {k:int(both[k]) for k in NUMBERS}
    need(values['emit_success']//10000 == shown and
         values['lookups'] == values['misses']+int(f['hit_full'])+int(f['hit_prefix']) and
         values['miss_pc'] <= values['misses'])
    values.update(status=int(r['status']), rip=int(p['rip'],16), shown=shown)
    return values


def parse(raw):
    lines = raw.split(b'\n')[:-1]
    need(lines.count(CUT) == 1)
    where = lines.index(CUT)
    need(not any(t.startswith((b'native-presenter frame=', b'native-presenter capture=',
                               b'native-presenter close ', b'stop=')) for t in lines[where+1:]))
    left, right, sizes = [], [], []
    for i, t in enumerate(lines):
        if t.startswith(b'native syncs='):
            m = SYNC.fullmatch(t)
            need(m and int(m[1]) == (len(sizes)+1)*10000)
            sizes.append(int(m[2]))
        if t.startswith(b'progress '):
            need(i+2 < len(lines) and lines[i+1].startswith(b'runtime-stats ') and
                 lines[i+2].startswith(b'fixed-cache-stats '))
            row = sample(lines[i:i+3], len(sizes))
            (left if i < where else right).append(row)
    all_rows = left + right
    for a,b in zip(all_rows, all_rows[1:]):
        need(all(b[k] >= a[k] for k in NUMBERS) and
             all(b[k] > a[k] for k in ('retired','elapsed-ns','calls')))
    for kind in (b'runtime-stats ', b'fixed-cache-stats '):
        need(sum(t.startswith(kind) for t in lines) == len(all_rows))
    need(2 <= len(right) <= len(left))
    return left, right, sizes


def describe(rows, sizes):
    a,b = rows[0],rows[-1]
    delta = {k:b[k]-a[k] for k in NUMBERS}
    need(delta['misses'] and delta['lookups'] and delta['elapsed-ns'])
    hist = Counter(sizes[a['shown']:b['shown']])
    need(hist and hist.total() == b['shown']-a['shown'])
    halted = [r for r in rows if r['status'] == 12]
    return dict(first_retired=a['retired'], last_retired=b['retired'], samples=len(rows),
                halted_samples=len(halted), budget_samples=len(rows)-len(halted),
                at_safe_halt=sum(r['rip']==RIP for r in halted),
                max_consecutive_halted=max_span(rows), delta=delta,
                retired_per_second=delta['retired']*10**9//delta['elapsed-ns'],
                misses_per_million_lookups=delta['misses']*10**6//delta['lookups'],
                pc_misses_per_million_misses=delta['miss_pc']*10**6//delta['misses'],
                sample_every_n_syncs=10000, sample_size_count=hist.total(),
                sample_mean_bytes_milli=sum(n*freq for n,freq in hist.items())*1000//hist.total(),
                most_frequent_sample_bytes=hist.most_common(5))


def max_span(rows):
    best = span = 0
    for row in rows:
        span = span+1 if row['status']==12 else 0
        best = max(span,best)
    return best


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('snapshot','system-map','vmlinuz','launcher'):
        parser.add_argument('--'+key, type=Path, required=True)
    opt = parser.parse_args()
    for name,pin in SOURCE.items():
        read(ROOT/name,pin)
    launcher = read(opt.launcher,LAUNCH,36236)
    need(b' nokaslr ' in launcher and KERNEL.encode() in launcher)
    info = json.loads(read(opt.snapshot/'snapshot.json',PROOF))
    need(info['files']['runner.log'] == {'size':8135528,'sha256':LOG})
    kernel = read(opt.vmlinuz,KERNEL,15128968)
    frame = kernel[21196:21196+14891023]
    need(sha(frame)=='162621e63d7ec4aa666f36dde87f8f130feb5c246e3c20174fe3c60e089377da')
    elf = subprocess.run(['zstd','-qdc'],input=frame,stdout=subprocess.PIPE,check=True).stdout
    need(len(elf) == 66692624 and sha(elf) == ELF)
    address = locate(read(opt.system_map, MAP, 9161619),elf)
    left,right,sizes = parse(read(opt.snapshot/'runner.log', LOG,8135528))
    need(len(left)==1002 and len(right)==167)
    print(json.dumps(dict(schema='p1-g10-halt-samples-v1', snapshot_sha256=PROOF,
                          runner_prefix_sha256=LOG, last_frame=1659, address=address,
                          before=describe(left[-len(right):],sizes), after=describe(right,sizes),
                          whole_prefix_samples=len(left)+len(right),
                          whole_prefix=describe(left+right,sizes)),sort_keys=True,indent=2))


if __name__ == '__main__':
    main()
