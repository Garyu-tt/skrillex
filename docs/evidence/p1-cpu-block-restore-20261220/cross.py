#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hand the same synthetic byte stream to a separately built backend."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import types

HERE = Path(__file__).resolve().parent
MODES = ('USIR', 'A57')
PINS = {
    15: '0f1556ee7d6b2086c9fb3c6c2843a52e063f1c00fc2460a767fa4f058772ce3a',
    17: '3262cfd7f2479b2964d30d7f59a245a6a570f8299bf81d1e1873877e7761ca52',
    19: '6ef20643a0f92eb574acb31cff03d0580d9c703e102c732c627a354d5d08575f',
}


def run(f, binaries, backend, action, cut, record=b'', reject=False):
    exe = binaries[backend]
    command = (['qemu-aarch64', '-cpu', 'cortex-a57'] if backend else [])
    cp = subprocess.run([*command, exe, action, str(cut)], cwd=exe.parent,
                        capture_output=True, input=record, timeout=30)
    text = cp.stderr.splitlines()
    if reject:
        wanted = [b'rejected'] + ([b'native replay total syncs=0'] if backend else [])
        f.check(cp.returncode == 2 and text == wanted and not cp.stdout, 'unexpected admission')
        return
    f.check(cp.returncode == 0 and len(text) == 1+backend, 'backend failed')
    data = cp.stdout
    resume = action == 'resume'
    done = resume or cut == 35
    f.check(len(data) == f.TOTAL, 'size')
    f.check_wire(data, 35 if done else cut, 1 + resume)
    trace = (('010' if cut == 19 else '1010') if resume else
             ('01010' if done else '010' if cut == 19 else '01'))
    f.check(text[0].decode('ascii').split() ==
            [f.sha(data), str(int(not resume)), str(int(done)), trace], 'sector or IRQ replay')
    if backend:
        label = b'native replay total syncs='
        f.check(text[1].startswith(label) and int(text[1][len(label):]) > 0, 'cold JIT')
    return data


def main(root):
    import hashlib
    src = (HERE/'run.py').read_bytes()
    if hashlib.sha256(src).hexdigest() != '2ff070f930765fc8ae87dc38f78b344d38fddc539c24587a071a010eb11c0df2':
        raise ValueError('driver')
    f = types.ModuleType('joint')
    f.__file__ = str(HERE/'run.py')
    exec(compile(src, f.__file__, 'exec'), f.__dict__)
    with tempfile.TemporaryDirectory(prefix='joint-cross-') as name:
        binaries = []
        for backend, label in enumerate(MODES):
            folder = Path(name)/label
            folder.mkdir()
            binaries.append(f.build(root, folder, False, bool(backend)))
        for b in (0, 1):
            baseline = run(f, binaries, b, 'oracle', 35)
            f.check(f.sha(baseline) == f.FULL, 'continuous')
            for cut, digest in PINS.items():
                stream = run(f, binaries, b, 'pause', cut)
                f.check(f.sha(stream) == digest, 'source prefix')
                # The destination receives the original bytes with no conversion.
                end = run(f, binaries, 1-b, 'resume', cut, stream)
                f.check(end == baseline[:56] + b'\x02' + baseline[57:], 'different final')
                bad = bytearray(stream)
                bad[f.DMA+0x182] ^= 1
                run(f, binaries, 1-b, 'resume', cut, bad, True)
                print(f'{MODES[b]} to {MODES[1-b]} cut={cut} reads=0,1 final={f.sha(end)}')
        print('PASS 6 cross-backend transfers, 6 changed used indices rejected')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, required=True)
    main(parser.parse_args().root.resolve(strict=True))
