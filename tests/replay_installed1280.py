#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic hosted-memory execution and CLI isolation. No OS, display or input."""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from linux_direct16_windows import aliases
from linux_replay_cli import image


FLAG = '--installed1280'
LABEL = (b'hosted-layout=installed1280 installer-capable=0 ram-mib=1280 '
         b'mapped=1342177280 e820-ram=1341784064')


def program(code):
    data = image()
    data[3072:3072+len(code)] = code
    return data


def memory_probe(physical):
    # COM1, physical address via the initial identity map, byte store/read, HLT.
    return program(bytes.fromhex('ba f8 03 00 00 bf') + struct.pack('<I', physical)
                   + bytes.fromhex('b0 59 88 07 8a 07 ee f4'))


def check_boundaries(invoke):
    for stop in (0x20000000, 0x40200000, 0x50400000):
        # A complete one-byte HLT at the last address of a bank must execute.
        start = b'\xbf' + struct.pack('<I', stop - 1)
        r = invoke(program(start + bytes.fromhex('c6 07 f4 ff e7')), [FLAG])
        assert r.returncode == 3 and not r.stdout and b'stop=guest halted' in r.stderr, r
        assert f'rip={stop:016x} retired=4 '.encode() in r.stderr, r
        # The next fetch byte, a straddling write and a straddling read all fault.
        for operation, retired in (('c6 07 b0 ff e7', 3), ('66 c7 07 41 41 f4', 1), ('66 8b 07 f4', 1)):
            r = invoke(program(start + bytes.fromhex(operation)), [FLAG])
            assert r.returncode == 3 and not r.stdout and b'stop=guest interrupt or segment fault' in r.stderr, r
            assert f'memory={stop:016x}'.encode() in r.stderr and f'retired={retired} '.encode() in r.stderr, r
        # A guest may change PD0[16] to translate 32 MiB to the hole. Translation
        # succeeds, but no host RAM can back the read, write or execution there.
        remap = (bytes.fromhex('bf 80 20 07 00 c7 07') + struct.pack('<I', stop | 0x83)
                 + bytes.fromhex('bf 00 00 00 02'))
        for operation in ('8b 07 f4', 'c6 07 f4 f4', 'ff e7'):
            r = invoke(program(remap + bytes.fromhex(operation)), [FLAG])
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
                r = invoke(program(code), [FLAG])
                assert r.returncode == 3, r
                if count == 16:
                    expected = b'Y' if operation == 'f3 aa' else code[15:16]
                    assert r.stdout == expected and b'stop=guest halted' in r.stderr, r
                else:
                    assert not r.stdout and b'stop=guest interrupt or segment fault' in r.stderr, r
                    assert b'rcx=0000000000000001' in r.stderr and f'memory={stop:016x}'.encode() in r.stderr, r


def check_zstd(folder, invoke):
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
    options = [FLAG, '--native-kernel-zstd', '--cmdline=ZSTD nokaslr', '--rng-seed-host']
    first = invoke(data, options)
    assert first.returncode == 3 and first.stdout == b'EZIBCD\0', first
    assert b'rng-seed-host setup-type=9 bytes=32' in first.stderr
    assert first.stderr.count(b'native-kernel-zstd load=') == 4 and LABEL in first.stderr
    # Keep the compressed base read-only, with an independent fresh bounded file.
    disk = [f'--disk-zstd={base}', f'--disk-cow={cow}', '--disk-cow-limit-mib=128']
    for bad in [disk[:2], disk[1:], disk + ['--profile16'], disk + [FLAG]]:
        test = invoke(data, options + bad)
        assert test.returncode == 2 and not test.stdout and not cow.exists(), test
    result = invoke(data, options+disk)
    assert result.returncode == 3 and result.stdout == b'EvIBCD\0', result
    assert LABEL in result.stderr and 0 < cow.stat().st_size <= 128*1024*1024
    assert base.read_bytes() == original and hashlib.sha256(raw.read_bytes()).hexdigest() == digest


def main():
    kind, normal, optional, *prefix = sys.argv[1:]
    assert kind in ('native','reference','zstd')
    mode = 'native' if kind == 'native' else 'reference'
    if kind == 'native':
        prefix += ['-cpu', 'cortex-a57']
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        kernel, initrd = folder / 'synthetic', folder / 'disk'
        initrd.write_bytes(b'I')

        def invoke(data, opts, mib='1280', budget='500', app=optional, init=True):
            kernel.write_bytes(data)
            command = [*prefix, app, str(kernel), str(initrd) if init else '-', mib, budget, mode, *opts]
            result = subprocess.run(command, capture_output=True, timeout=60)
            assert kernel.read_bytes() == data and initrd.read_bytes() == b'I'
            return result

        def bad(options, **kwargs):
            r = invoke(image(), options, **kwargs)
            assert r.returncode == 2 and not r.stdout and LABEL not in r.stderr, r
            assert b'Usage:' in r.stderr, r
            return r

        assert FLAG.encode() not in bad([FLAG], app=normal).stderr
        assert FLAG.encode() in bad([]).stderr
        bad(['--profile16'])
        bad([FLAG, FLAG])
        bad([FLAG, '--profile16'])
        bad(['--profile16', FLAG])
        bad([FLAG+'=1'])
        bad([FLAG], init=False)
        bad([FLAG, '--max-calls=0'])
        bad([FLAG, '--extended-boot-budget', '--graphics-boot-budget'])
        bad([FLAG], budget='12000000001')
        bad([FLAG, f'--disk-rw={folder/"missing"}'])
        for invalid in ['32','1024','1279','1281','1536','3072','01280']:
            bad([FLAG], mib=invalid)
        for mib in ['1536','3072']:
            result = invoke(image(), ['--profile16'], mib)
            assert result.returncode == 3 and result.stdout == b'cI', result
            assert b'profile=16 ' in result.stderr and LABEL not in result.stderr
        if kind != 'native':
            for app in [normal,optional]:
                result = invoke(image(), [], '64', app=app)
                assert result.returncode == 3 and result.stdout == b'cI', result
        for opts in ([FLAG], ['--graphics-boot-budget', FLAG, '--max-calls=1650000'],
                     [FLAG,'--runtime-stats','--code-fingerprint']):
            result = invoke(image(bit_rmw=True), opts)
            assert result.returncode == 3 and result.stdout == b'cI', result
            assert LABEL in result.stderr and b'profile=16 ' not in result.stderr
            assert b'initrd-at=503ff000' in result.stderr
        # Alternate between low/high canonical windows, including exact budget exhaustion.
        pair = aliases(96, 0xffffff8000000000)
        high = invoke(pair, [FLAG])
        assert high.returncode == 3 and high.stdout == b'W' and b'retired=393 ' in high.stderr, high
        short = invoke(pair, [FLAG], budget='134')
        assert short.returncode == 3 and not short.stdout and b'retired=134 ' in short.stderr, short
        hole = invoke(aliases(1, 0x0000800000000000), [FLAG])
        assert hole.returncode == 3 and not hole.stdout and b'stop=execution failed' in hole.stderr, hole
        assert b'memory=0000800001000280' in hole.stderr, hole
        absent = invoke(aliases(1, 0xfffffe8000000000), [FLAG])
        assert absent.returncode == 3 and not absent.stdout and b'memory=fffffe8001000280' in absent.stderr, absent
        assert b'stop=guest interrupt or segment fault' in absent.stderr, absent
        check_boundaries(invoke)
        for addr in [0x1fffffff, 0x20200000, 0x401fffff, 0x40400000, 0x503fffff]:
            r = invoke(memory_probe(addr), [FLAG])
            assert r.returncode == 3 and r.stdout == b'Y' and b'stop=guest halted' in r.stderr, r
        for addr in [0x20000000, 0x40200000, 0x50400000, 0x5df01000]:
            r = invoke(memory_probe(addr), [FLAG])
            assert r.returncode == 3 and not r.stdout and b'stop=guest interrupt or segment fault' in r.stderr, r
            assert f'memory={addr:016x}'.encode() in r.stderr, r
        if kind == 'zstd':
            check_zstd(folder, invoke)
    print(f'installed1280 {kind} isolated CLI, windows, exact budget and physical boundaries: PASS')


if __name__ == '__main__':
    main()
