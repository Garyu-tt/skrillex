#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a Linux AMD64 oracle, verify the bytes with GNU objdump and run it.

    python3 -B check_sse_half_store_oracle.py
    python3 -B check_sse_half_store_oracle.py --cc clang

Only the sibling C file is compiled. No guest library is read or executed.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


SOURCE = Path(__file__).resolve().with_name('x64_sse_half_store_oracle.c')
FORMS = (
    ('movlps', '', '0f 13', '23c'),
    ('movlps', '_250', '0f 13', '250'),
    ('movlpd', '', '66 0f 13', '23c'),
    ('movhps', '', '0f 17', '23c'),
    ('movhpd', '', '66 0f 17', '23c'),
)
PASS = 'AMD64 MOVLPS/MOVLPD/MOVHPS/MOVHPD store oracle: PASS'


def verify(disassembly):
    symbols = {}
    current = None
    for line in disassembly.splitlines():
        label = re.fullmatch(r'[0-9a-f]+ <((?:probe|reg)_mov[^>]+)>:', line)
        if label:
            current = symbols.setdefault(label[1], [])
        elif not line.strip():
            current = None
        elif current is not None:
            fields = line.strip().split('\t')
            if len(fields) >= 3 and re.fullmatch(r'[0-9a-f]+:', fields[0]):
                current.append((bytes.fromhex(fields[1]), ' '.join(fields[2].split())))
    observations = []
    for name, suffix, opcode, displacement in FORMS:
        rows = symbols['probe_' + name + suffix]
        offset = int(displacement, 16).to_bytes(4, 'little')
        target = bytes.fromhex(opcode + ' 83') + offset
        expected = f'{name} QWORD PTR [rbx+0x{displacement}],xmm0'
        pos, = [i for i, row in enumerate(rows) if row == (target, expected)]
        if not rows[pos-1][1].startswith('fxsave64 ') or not rows[pos+1][1].startswith('mov '):
            raise ValueError(f'{name} not bracketed by the state captures')
        observations.append(f'{target.hex(" ")}  {expected}')
        if not suffix:
            # GNU objdump may split a reserved encoding into several rows
            # and append alignment padding after the final RET.
            raw = b''.join(data for data, _ in symbols['reg_' + name])
            if not raw.startswith(bytes.fromhex('f3 0f 1e fa ' + opcode + ' c3 c3')):
                raise ValueError(f'wrong ModR/M register encoding for {name}')
    return observations


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='cc')
    parser.add_argument('--objdump', default='objdump')
    args = parser.parse_args()
    if sys.platform != 'linux' or os.uname().machine != 'x86_64':
        print('SKIP: requires Linux AMD64 LP64')
        return 77
    with tempfile.TemporaryDirectory(prefix='sse-store-') as tmp:
        work = Path(tmp).resolve()
        binary = work / 'oracle'
        env = dict(os.environ, TMPDIR=str(work), LC_ALL='C')

        def run(command):
            return subprocess.run(command, cwd=work, env=env, stdout=subprocess.PIPE,
                                  check=True, text=True, timeout=30).stdout

        run([args.cc, '-m64', '-std=c11', '-O2', '-Wall', '-Wextra', '-Wpedantic',
             '-Werror', str(SOURCE), '-o', str(binary)])
        observations = verify(run([args.objdump, '-dw', '-Mintel', str(binary)]))
        lines = run([str(binary)]).splitlines()
        expected = [
            f'stores=2080 page_bytes={os.sysconf("SC_PAGE_SIZE")} cross_page=560 '
            'address_mod16=all guard_edges=both',
            'checked=both-pages,16-GPR,16-XMM,RFLAGS,MXCSR',
            'modrm=c3 SIGILL=4 core_dumps=0',
            PASS,
        ]
        if lines != expected:
            raise ValueError('incomplete or unexpected oracle output')
        print(*observations, *lines, sep='\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
