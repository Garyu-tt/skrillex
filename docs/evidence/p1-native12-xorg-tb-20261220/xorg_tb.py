#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""QEMU user-mode Xorg -help. Model only PC tags. No trace goes to disk."""
import argparse
from array import array
from collections import Counter, OrderedDict
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import statistics
import subprocess
import sys


QEMU = Path('/usr/bin/qemu-x86_64')
BWRAP = Path('/usr/bin/bwrap')
PINS = {
    'qemu': '01c5bf0e3ba75c5ba74f974a1ecd27892dce70ed99dd496935aac6cd81ef6568',
    'bwrap': '523da3e7399044be5163aee6f57a77a6bef7454376e28f0a0627920bae1b76b6',
    'Xorg': 'f90b527b655f1cd38311e42360e3131d6b034ddac14129427063a9f1c1c6a705',
    'loader': 'cd4df4f3c7b83673d61189bf2eaebd33ca4f2853ab9772b8a25e025ef99b1e81',
    'libs': '52b7af472a07f1c1f4aa1982fb1bc2410c1dd9867876d07bb86e6277bcb4696e',
    'help_stderr': '0efe03b4ce1d1a9c30cee92d07b8c86426b88d3fcb52abeb7ad75423f8a8997b',
}
LD = 'ld-linux-x86-64.so.2'
APP = '/usr/lib/xorg/Xorg'
LIBDIR = '/lib/x86_64-linux-gnu'
TRACE = re.compile(rb'Trace 0: 0x[0-9a-f]+ \[([0-9a-f]+)/([0-9a-f]{16})/([0-9a-f]+)/([0-9a-f]+)\] ?\n')
SLOTS = 1536
MASK = (1 << 64) - 1


def check(ok, text):
    if not ok:
        raise ValueError(text)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def verify(app, libs):
    files = sorted(libs.iterdir())
    check(len(files) == 56 and all(p.is_file() and not p.is_symlink() for p in files), 'ELF directory differs')
    seals = ''.join(f'{sha(p.read_bytes())}  {p.name}\n' for p in files)
    for key, path in [('qemu', QEMU), ('bwrap', BWRAP), ('Xorg', app), ('loader', libs / LD)]:
        check(sha(path.read_bytes()) == PINS[key], 'changed ' + key)
    check(sha(seals.encode()) == PINS['libs'], 'dependency set differs')


def limits():
    for kind, size in [(resource.RLIMIT_CORE, 0), (resource.RLIMIT_CPU, 8),
                       (resource.RLIMIT_FSIZE, 64 << 20), (resource.RLIMIT_AS, 1 << 30)]:
        resource.setrlimit(kind, (size, size))


def parse_trace(stream):
    # QEMU logs a host pointer, then [CS base / guest PC / flags / cflags].
    # Keep neither the host pointer nor the addresses in the published data.
    ids, order, contexts = {}, array('I'), set()
    full = hashlib.sha256()
    for number, line in enumerate(stream, 1):
        match = TRACE.fullmatch(line)
        check(match, f'unexpected trace record {number}')
        contexts.add((match[1], match[3], match[4]))
        pc = int(match[2], 16)
        order.append(ids.setdefault(pc, len(ids)))
        full.update(pc.to_bytes(8, 'little'))
    check(order and len(contexts) == 1, 'empty stream or multiple translation contexts')
    return list(ids), order, full.hexdigest()


def invoke(app, libs, mode):
    cmd = [str(BWRAP), '--unshare-all', '--unshare-net', '--new-session', '--die-with-parent',
           '--clearenv', '--setenv', 'LC_ALL', 'C', '--setenv', 'HOME', '/scratch',
           '--setenv', 'PATH', '/usr/sbin:/usr/bin:/sbin:/bin',
           '--ro-bind', str(QEMU), '/qemu', '--ro-bind', str(app), APP,
           '--ro-bind', str(libs), LIBDIR, '--ro-bind', str(libs / LD), '/lib64/' + LD,
           '--proc', '/proc', '--size', '1048576', '--tmpfs', '/scratch', '--chdir', '/scratch',
           '--', '/qemu', '-tb-size', '16']
    if mode == 'list':
        cmd += ['-E', 'LD_TRACE_LOADED_OBJECTS=1']
    if mode == 'trace':
        cmd += ['-d', 'exec,nochain', '-D', '/proc/self/fd/1']
    # The logger reopens fd 1, obtaining a distinct file offset. A regular
    # stdout write advances the original offset, which must remain zero.
    with os.fdopen(os.memfd_create('q-out'), 'w+b') as out, os.fdopen(os.memfd_create('q-err'), 'w+b') as err:
        proc = subprocess.run(cmd + [APP, '-help'], cwd=Path(__file__).resolve().parent,
                              env={'LC_ALL': 'C'}, stdin=subprocess.DEVNULL, stdout=out, stderr=err,
                              timeout=12, preexec_fn=limits)
        check(proc.returncode == 0, f'{mode} exit {proc.returncode}')
        err.seek(0)
        stderr = err.read(6667)
        if mode == 'list':
            check(not stderr and out.tell() < 16384, 'loader list failed')
            out.seek(0)
            lines = out.read().decode().splitlines()
            names = []
            for line in lines:
                token = line.strip().split(' (')[0]
                if token in ('linux-vdso.so.1', '/lib64/' + LD):
                    continue
                name, loaded = token.split(' => ')
                check(loaded == LIBDIR + '/' + name and (libs / name).is_file(), 'foreign dependency')
                names.append(name)
            check(len(lines) == 35 and len(set(names)) == len(names) == 33, 'different loader closure')
            return len(names)
        check(out.tell() == 0 and len(stderr) == 6666 and sha(stderr) == PINS['help_stderr'], 'usage changed')
        size = os.fstat(out.fileno()).st_size
        if mode == 'plain':
            check(size == 0, 'unexpected help stdout')
            return
        check(mode == 'trace' and 0 < size < 64 << 20, 'bad trace size')
        out.seek(0)
        return parse_trace(out)


def original(pc):
    return (pc >> 1) ^ (pc >> 7)


def fold10(pc):
    x = pc ^ (pc >> 40)
    x ^= x >> 20
    return x ^ (x >> 10)


def mixed(pc):
    x = ((pc ^ (pc >> 33)) * 0xFF51AFD7ED558CCD) & MASK
    x = ((x ^ (x >> 33)) * 0xC4CEB9FE1A85EC53) & MASK
    return x ^ (x >> 33)


def page_xor(pc):
    return original(pc) ^ (pc >> 12) ^ (pc >> 23)


def lru(order, pcs, slots, ways, mix):
    """Return one miss bit per reference. Every run starts with empty sets."""
    check(slots >= ways > 0 and slots % ways == 0, 'invalid geometry')
    sets = [OrderedDict() for _ in range(slots // ways)]
    # Sets divide slots, so the two modulo operations reduce to one.
    target = [sets[mix(pc) % len(sets)] for pc in pcs]
    flags = bytearray(len(order))
    for i, tag in enumerate(order):
        row = target[tag]
        if tag in row:
            row.move_to_end(tag)
        else:
            flags[i] = 1
            if len(row) == ways:
                row.popitem(last=False)
            row[tag] = None
    return flags


def working(order):
    counts = sorted(Counter(order).values(), reverse=True)
    n = len(order)
    top90 = accumulated = 0
    while 10 * accumulated < 9 * n:
        accumulated += counts[top90]
        top90 += 1
    ws = {}
    for width in (4096, 32768, 131072):
        parts = [len(set(order[i:i + width])) for i in range(0, n - width + 1, width)]
        if parts:
            ws[width] = [len(parts), min(parts), statistics.median(parts), max(parts)]
    return {'distinct': len(counts), 'once': counts.count(1), 'pcs_for_90pct': top90,
            'top10_pct': round(100 * sum(counts[:10]) / n, 4), 'windows': ws}


def analyze(pcs, order, digest):
    baseline = lru(order, pcs, SLOTS, SLOTS, original)
    capacity = {SLOTS: sum(baseline)}
    for size in (128, 256, 512, 768, 1024, 2048, 3072, 4096, 8192):
        capacity[size] = sum(lru(order, pcs, size, size, original))
    models = {}
    for label, func in [('stock', original), ('fold10', fold10), ('mixed', mixed), ('page_xor', page_xor)]:
        for ways in ((1, 2, 4, 8, 16) if func is original else (2, 4)):
            flags = lru(order, pcs, SLOTS, ways, func)
            misses = sum(flags)
            # Fully associative LRU can also lose when a set protects a tag.
            only_set = sum(1 for i, miss in enumerate(flags) if miss and not baseline[i])
            only_fa = capacity[SLOTS] + only_set - misses
            check(only_fa >= 0 and misses >= len(pcs), 'miss accounting')
            models[f'{label}_{ways}'] = [misses, only_set, only_fa]
    return {'pc_sha256': digest, 'tag_order_sha256': sha(order.tobytes()), 'tb_starts': len(order),
            'working': working(order), 'fully_associative_misses': dict(sorted(capacity.items())), 'models': models}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('xorg', type=Path)
    parser.add_argument('libs', type=Path)
    parser.add_argument('--runs', type=int, choices=range(1, 6), default=3)
    args = parser.parse_args()
    check(sys.byteorder == 'little' and array('I').itemsize == 4, 'requires little-endian u32')
    os.nice(19)
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    app, libs = args.xorg.resolve(strict=True), args.libs.resolve(strict=True)
    verify(app, libs)
    loaded = invoke(app, libs, 'list')
    invoke(app, libs, 'plain')
    trials = [analyze(*invoke(app, libs, 'trace')) for _ in range(args.runs)]
    verify(app, libs)
    print(json.dumps({'scope': 'QEMU TB starts, PC-only exact LRU, no Skrillex timing',
                      'sha256': PINS, 'linked_dsos_except_loader_and_vdso': loaded, 'exit': 0,
                      'stdout_bytes': 0, 'stderr_bytes': 6666, 'slots': SLOTS,
                      'window_columns': ['count', 'min', 'median', 'max'],
                      'model_columns': ['misses', 'set_miss_fa_hit', 'set_hit_fa_miss'],
                      'different_pc_streams': len({t['pc_sha256'] for t in trials}),
                      'different_tag_orders': len({t['tag_order_sha256'] for t in trials}),
                      'trials': trials}, indent=2))


if __name__ == '__main__':
    main()
