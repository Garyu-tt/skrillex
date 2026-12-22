#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic hosted-memory execution and CLI isolation. No OS, display or input.

Append 1216 after any QEMU prefix to test the separate 1216 MiB binary.
The existing invocations retain the 1280 MiB layout.
"""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from linux_direct16_windows import aliases
from linux_replay_cli import image


TOP = {'1280': 0x50400000, '1216': 0x4c400000}


def checked_layout(stderr, size):
    mapped = int(size) << 20
    label = (f'hosted-layout=installed{size} installer-capable=0 ram-mib={size} '
             f'mapped={mapped} e820-ram={mapped - 0x60000} kernel=').encode()
    rows = [line for line in stderr.splitlines() if line.startswith(b'hosted-layout=')]
    assert len(rows) == 1 and rows[0].startswith(label), rows
    assert rows[0].endswith(f' initrd-at={TOP[size] - 4096:08x}'.encode()), rows
    assert b'profile=16 ' not in stderr


def program(code):
    data = image()
    data[3072:3072+len(code)] = code
    return data


def memory_probe(physical):
    # COM1, physical address via the initial identity map, byte store/read, HLT.
    return program(bytes.fromhex('ba f8 03 00 00 bf') + struct.pack('<I', physical)
                   + bytes.fromhex('b0 59 88 07 8a 07 ee f4'))


def check_e820(invoke, flag, top):
    # Emit the E820 count and the last two complete boot_params entries via
    # COM1. Read one low byte per MOV EAX,[RSI+disp32], OUT DX,AL pair.
    tail = 0x2d0 + 6 * 20
    code = bytearray.fromhex('ba f8 03 00 00')
    for offset in (0x1e8, *range(tail, tail + 40)):
        code += b'\x8b\x86' + struct.pack('<I', offset) + b'\xee'
    result = invoke(program(code + b'\xf4'), [flag])
    expected = struct.pack('<BQQIQQI', 8, 0x40400000, top - 0x40400000, 1,
                           top, 0x60400000 - top, 2)
    assert result.returncode == 3 and b'stop=guest halted' in result.stderr, result
    assert result.stdout == expected, result


def check_boundaries(invoke, flag, top):
    for stop in (0x20000000, 0x40200000, top):
        # A complete one-byte HLT at the last address of a bank must execute.
        start = b'\xbf' + struct.pack('<I', stop - 1)
        r = invoke(program(start + bytes.fromhex('c6 07 f4 ff e7')), [flag])
        assert r.returncode == 3 and not r.stdout and b'stop=guest halted' in r.stderr, r
        assert f'rip={stop:016x} retired=4 '.encode() in r.stderr, r
        # The next fetch byte, a straddling write and a straddling read all fault.
        for operation, retired in (('c6 07 b0 ff e7', 3), ('66 c7 07 41 41 f4', 1), ('66 8b 07 f4', 1)):
            r = invoke(program(start + bytes.fromhex(operation)), [flag])
            assert r.returncode == 3 and not r.stdout and b'stop=guest interrupt or segment fault' in r.stderr, r
            assert f'memory={stop:016x}'.encode() in r.stderr and f'retired={retired} '.encode() in r.stderr, r
        # A guest may change PD0[16] to translate 32 MiB to the hole. Translation
        # succeeds, but no host RAM can back the read, write or execution there.
        remap = (bytes.fromhex('bf 80 20 07 00 c7 07') + struct.pack('<I', stop | 0x83)
                 + bytes.fromhex('bf 00 00 00 02'))
        for operation in ('8b 07 f4', 'c6 07 f4 f4', 'ff e7'):
            r = invoke(program(remap + bytes.fromhex(operation)), [flag])
            cause = b'PC outside executable code' if operation == 'ff e7' else b'memory fault'
            assert r.returncode == 3 and not r.stdout and b'stop=guest ' + cause in r.stderr, r
            assert b'memory=0000000002000000' in r.stderr, r
        # REP STOSB / MOVSB from the code page. A cold write requires A/D
        # updates. Subsequent elements may use the checked page path. A fault
        # after 16 bytes must preserve restart state with one element pending.
        for operation in ('f3 aa', 'f3 a4'):
            for count in (16, 17):
                code = (bytes.fromhex('ba f8 03 00 00 b0 59 be 00 02 00 01 bf')
                        + struct.pack('<I', stop - 16) + b'\xb9' + struct.pack('<I', count)
                        + bytes.fromhex(operation + ' 8a 47 ff ee f4'))
                r = invoke(program(code), [flag])
                assert r.returncode == 3, r
                if count == 16:
                    expected = b'Y' if operation == 'f3 aa' else code[15:16]
                    assert r.stdout == expected and b'stop=guest halted' in r.stderr, r
                else:
                    assert not r.stdout and b'stop=guest interrupt or segment fault' in r.stderr, r
                    assert b'rcx=0000000000000001' in r.stderr and f'memory={stop:016x}'.encode() in r.stderr, r


def check_zstd(folder, invoke, size, flag, other):
    from linux_kernel_zstd_cli import bz_fixture, compressor, elf_fixture
    from replay_compressed_disk import load
    pack = load('installed_pack', Path(__file__).resolve().parents[1]/'tools/linux/pack_compressed_disk.py')
    raw, base, cow = [folder / n for n in ('raw', 'frozen.skrz', 'fresh.cow')]
    raw.write_bytes(b'X' * 65536 + bytes(65536))
    digest = hashlib.sha256(raw.read_bytes()).hexdigest()
    pack.pack(raw, base, expected=digest)
    original = base.read_bytes()
    elf = elf_fixture()
    data = bytearray(bz_fixture(compressor()(elf) + struct.pack('<I', len(elf))))
    struct.pack_into('<I', data, 0x268, 0x100)
    struct.pack_into('<4sIII', data, 2816, b'LToP', 16, 16, 0x80000009)
    options = [flag, '--native-kernel-zstd', '--cmdline=ZSTD nokaslr', '--rng-seed-host']
    first = invoke(data, options)
    assert first.returncode == 3 and first.stdout == b'EZIBCD\0', first
    assert b'rng-seed-host setup-type=9 bytes=32' in first.stderr
    assert first.stderr.count(b'native-kernel-zstd load=') == 4
    checked_layout(first.stderr, size)
    # Keep the compressed base read-only, with an independent fresh bounded file.
    disk = [f'--disk-zstd={base}', f'--disk-cow={cow}', '--disk-cow-limit-mib=128']
    for bad in [disk[:2], disk[1:], disk + ['--profile16'], disk + [flag], disk + [other]]:
        test = invoke(data, options + bad)
        assert test.returncode == 2 and not test.stdout and not cow.exists(), test
    result = invoke(data, options+disk)
    assert result.returncode == 3 and result.stdout == b'EvIBCD\0', result
    checked_layout(result.stderr, size)
    assert 0 < cow.stat().st_size <= 128*1024*1024
    assert base.read_bytes() == original and hashlib.sha256(raw.read_bytes()).hexdigest() == digest


def main():
    kind, normal, optional, *prefix = sys.argv[1:]
    size = prefix.pop() if prefix[-1:] == ['1216'] else '1280'
    assert '1216' not in prefix, '1216 must appear once at the end'
    top = TOP[size]
    flag = '--installed' + size
    stale = '1280' if size == '1216' else '1216'
    other = '--installed' + stale
    assert kind in ('native','reference','zstd')
    mode = 'native' if kind == 'native' else 'reference'
    if kind == 'native':
        prefix += ['-cpu', 'cortex-a57']
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        kernel, initrd = folder / 'synthetic', folder / 'disk'
        initrd.write_bytes(b'I')

        def invoke(data, opts, mib=size, budget='500', app=optional, init=True):
            kernel.write_bytes(data)
            command = [*prefix, app, str(kernel), str(initrd) if init else '-', mib, budget, mode, *opts]
            result = subprocess.run(command, capture_output=True, timeout=60)
            assert kernel.read_bytes() == data and initrd.read_bytes() == b'I'
            return result

        def bad(options, **kwargs):
            r = invoke(image(), options, **kwargs)
            assert r.returncode == 2 and not r.stdout and b'hosted-layout=' not in r.stderr, r
            assert b'Usage:' in r.stderr, r
            return r

        plain = bad([flag], app=normal).stderr
        usage = bad([]).stderr
        assert flag.encode() not in plain and other.encode() not in plain
        assert flag.encode() in usage and other.encode() not in usage
        bad([other], mib=stale, app=normal)
        bad([other], mib=stale)
        bad([other])
        bad([flag], mib=stale)
        bad([flag, other])
        bad([other, flag])
        bad(['--profile16'])
        bad([flag, flag])
        bad([flag, '--profile16'])
        bad(['--profile16', flag])
        bad([flag+'=1'])
        bad([flag], init=False)
        bad([flag, '--max-calls=0'])
        bad([flag, '--extended-boot-budget', '--graphics-boot-budget'])
        bad([flag], budget='12000000001')
        bad([flag, f'--disk-rw={folder/"missing"}'])
        for invalid in ['32', '1024', str(int(size)-1), str(int(size)+1), '1536', '3072',
                        '0'+size, '+'+size, ' '+size, size+' ', size+'MiB']:
            bad([flag], mib=invalid)
        for mib in ['1536','3072']:
            result = invoke(image(), ['--profile16'], mib)
            assert result.returncode == 3 and result.stdout == b'cI', result
            assert b'profile=16 ' in result.stderr and b'hosted-layout=' not in result.stderr
        if kind != 'native':
            for app in [normal,optional]:
                result = invoke(image(), [], '64', app=app)
                assert result.returncode == 3 and result.stdout == b'cI', result
        for opts in ([flag], ['--graphics-boot-budget', flag, '--max-calls=1650000'],
                     [flag,'--runtime-stats','--code-fingerprint']):
            result = invoke(image(bit_rmw=True), opts)
            assert result.returncode == 3 and result.stdout == b'cI', result
            checked_layout(result.stderr, size)
        # Alternate between low/high canonical windows, including exact budget exhaustion.
        pair = aliases(96, 0xffffff8000000000)
        high = invoke(pair, [flag])
        assert high.returncode == 3 and high.stdout == b'W' and b'retired=393 ' in high.stderr, high
        short = invoke(pair, [flag], budget='134')
        assert short.returncode == 3 and not short.stdout and b'retired=134 ' in short.stderr, short
        hole = invoke(aliases(1, 0x0000800000000000), [flag])
        assert hole.returncode == 3 and not hole.stdout and b'stop=execution failed' in hole.stderr, hole
        assert b'memory=0000800001000280' in hole.stderr, hole
        absent = invoke(aliases(1, 0xfffffe8000000000), [flag])
        assert absent.returncode == 3 and not absent.stdout and b'memory=fffffe8001000280' in absent.stderr, absent
        assert b'stop=guest interrupt or segment fault' in absent.stderr, absent
        check_e820(invoke, flag, top)
        check_boundaries(invoke, flag, top)
        for addr in [0x1fffffff, 0x20200000, 0x401fffff, 0x40400000, top-1]:
            r = invoke(memory_probe(addr), [flag])
            assert r.returncode == 3 and r.stdout == b'Y' and b'stop=guest halted' in r.stderr, r
        holes = [0x20000000, 0x40200000, top, 0x5df01000, 0x603fffff]
        if size == '1216':
            holes += [TOP['1280']-1, TOP['1280']]
        for addr in holes:
            r = invoke(memory_probe(addr), [flag])
            assert r.returncode == 3 and not r.stdout and b'stop=guest interrupt or segment fault' in r.stderr, r
            assert f'memory={addr:016x}'.encode() in r.stderr, r
        if kind == 'zstd':
            check_zstd(folder, invoke, size, flag, other)
    print(f'installed{size} {kind} isolated CLI, windows, exact budget and physical boundaries: PASS')


if __name__ == '__main__':
    main()
