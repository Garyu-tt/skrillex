#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Nested, guest-delivered interrupts across sealed synthetic CPU checkpoints."""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import struct
import subprocess as sp
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
BASE = 'p1-synthetic-checkpoint-20261220'
INPUTS = ('a11324411b63b4ae553aaa1a3167fe977e124d9f3c5d52c842c3f6a5375e6899',
          'aeca9f33af556f392edfa70cb3c6cb5cedae28bee0d98ccb42bf7fc842c3e361')
CUTS = (22, 37, 38, 41, 43, 46, 49)
RAM = 2*1024*1024


def check(ok, where):
    if not ok:
        raise ValueError(where)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def build(root, tmp, ubsan, qemu):
    folder = root/'docs/evidence'
    helper = folder/BASE/'run_checkpoint.py'
    check(sha(helper.read_bytes()) ==
          '70b5837301dee666c927cada6629c503d73342eabf2e01146b78869d626d7d8a', 'builder')
    # Reuse the earlier builder, including its non-system dependency manifest.
    spec = importlib.util.spec_from_file_location('earlier_checkpoint', helper)
    prior = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(prior)
    prior.HERE = HERE
    prior.FLAGS.append('-I'+str(folder))
    exe, meta = prior.build(root, tmp, ubsan, qemu)
    check(meta['source_set_sha256'] == INPUTS[qemu], 'Skrillex sources')
    print(f"compiler={meta['compiler']} ubsan={ubsan} qemu={qemu}")
    print(f"dependencies={meta['source_files']} sha256={INPUTS[qemu]}")
    print(f"fixture={meta['fixture_source_sha256']} runner={sha(Path(__file__).read_bytes())}")
    return exe


def verify(exe, qemu):
    cmd = ['qemu-aarch64', '-cpu', 'cortex-a57', str(exe)] if qemu else [str(exe)]
    syncs, checks = [], []

    def step(mode, target, raw=b'', reject=False):
        result = sp.run([*cmd, mode, str(target)], input=raw, capture_output=True,
                        cwd=exe.parent, timeout=30)
        err, w = result.stderr.splitlines(), result.stdout
        if reject:
            expected = [b'rejected checkpoint or continuation']
            if qemu:
                expected.append(b'native replay total syncs=0')
            check(result.returncode == 2 and not w and err == expected, ('rejection', err))
            return
        check(not result.returncode and len(err) == 1+qemu, (mode, target, err))
        digest, new_tx, tests = err[0].decode('ascii').split()
        check(len(w) == RAM+1236 and digest == sha(w), 'wire')
        calls, retired, phase, length = struct.unpack_from('<QQIB', w, 56)
        check((retired, phase) == (target, target % 8), 'retirement and phase')
        check(w[77:77+length] == b'ABCD'[:length], 'transcript')
        check(int(new_tx) == length - (raw[76] if raw else 0), 'duplicate output')
        check(calls == (raw[56] if raw else 0)+1, 'call count')
        if raw:
            check(int(tests) == (15 if raw[64]==22 else 16 if raw[64]<41 else 18), 'field controls')
            checks.append(int(tests))
        if qemu:
            prefix = b'native replay total syncs='
            check(err[1].startswith(prefix) and int(err[1][len(prefix):]) > 0, 'fresh publication')
            if raw:
                syncs.append(int(err[1][len(prefix):]))
        return w

    def equal(w, baseline, count):
        check(w == baseline[:56] + bytes([count]) + baseline[57:], 'unexpected state difference')

    full = step('oracle', 54)
    ram = full[-RAM:]
    check(struct.unpack_from('<5Q', ram, 0x8efd8) == (0x1003a, 16, 514, 0x8f000, 24), 'outer')
    check(struct.unpack_from('<5Q', ram, 0x8efa8) == (0x11018, 16, 514, 0x8efd8, 24), 'inner')
    check(ram[0x20000:0x20004] == bytes.fromhex('78563412'), 'store under both shadows')
    print(f'continuous={sha(full)} ram={sha(ram)}')
    prefixes = {}
    for n in CUTS:
        pause = prefixes[n] = step('pause', n)
        check(pause == step('oracle', n), 'stock prefix')
        resumed = step('resume', 54, pause)
        equal(resumed, full, 2)
    print(f'cuts={CUTS} resumed={sha(resumed)}')
    chain = prefixes[22]
    for count, n in enumerate((37, 41, 54), 2):
        chain = step('resume', n, chain)
        equal(chain, full if n == 54 else prefixes[n], count)
    print(f'chain=22,37,41,54 calls=4 sha256={sha(chain)}')
    w = prefixes[41]
    rejected = [b'', w[:-1], w+b'x', full]
    # Header, calls, phase, transcript, RSP, RIP, IDT and two stack frames.
    for offset in (8, 56, 72, 77, 81+4*8, 81+16*8,
                   -RAM+0x22200, -RAM+0x8efd8, -RAM+0x8efa8+24):
        bad = bytearray(w)
        bad[offset] ^= 1
        rejected.append(bad)
    for invalid in rejected:
        step('resume', 54, invalid, True)
    step('resume', 37, w, True)
    step('resume', 41, prefixes[37], True)
    print(f'rejected_images={len(rejected)} invalid_paths=2 field_checks={sum(checks)}')
    if qemu:
        print(f'fresh_restore_syncs={syncs}')
    print('PASS nested synthetic IRQ4/IRQ0 + two guest IRETQ, ABCD, only offset 56 differs')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=HERE.parents[2])
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--ubsan', action='store_true')
    modes.add_argument('--qemu', action='store_true')
    args = parser.parse_args()
    with TemporaryDirectory(prefix='nested-irq-') as name:
        exe = build(args.root.resolve(strict=True), Path(name), args.ubsan, args.qemu)
        verify(exe, args.qemu)


if __name__ == '__main__':
    main()
