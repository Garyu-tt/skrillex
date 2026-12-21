#!/usr/bin/env python3
"""Check the two early stock kernel transcripts offline. No guest or host input."""
import argparse
import hashlib
import json
from pathlib import Path
import re

KERNEL = 'fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be'
ELF = 'f883f62f6ac4bc06f4e295f74f16fccf10eece84c249aee772b4297a70ddf390'
INITRD = 'fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874'
COMMAND = ('console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 '
           'root=UUID=8f40a6a7-43c6-40df-8fe1-000000000002 ro rootwait '
           'systemd.unit=graphical.target nolapic noapic acpi=off hpet=disable')


def check(ok, why):
    if not ok:
        raise ValueError(why)


def read(path, size=1 << 20):
    check(not path.is_symlink() and path.is_file() and 0 < path.stat().st_size <= size, 'input')
    with path.open('rb') as f:
        data = f.read(size+1)
    check(0 < len(data) <= size, 'length')
    return data


def digest(b):
    return hashlib.sha256(b).hexdigest()


def inspect(raw, log, mib, budget):
    check(mib in (1280, 1536) and budget in (64000000, 256000000), 'case')
    rows = raw.decode('ascii').splitlines()
    info = log.decode('ascii').splitlines()
    check(not any(re.search('panic|Oops:|BUG:|Call Trace:', x) for x in rows), 'guest fault')
    lines = [re.sub(r'^\[\s*\d+\.\d+\] ', '', x) for x in rows]
    check(sum(x.startswith('Linux version 6.8.0-151-generic ') for x in lines) == 1 and
          [x for x in lines if x.startswith('Command line: ')] == ['Command line: '+COMMAND], 'guest')
    top = (mib+4) << 20
    first = top - ((38792704 + 4095) & ~4095)
    spans = [(0, 0xa0000, 'usable'), (0xa0000, 0x100000, 'reserved'),
             (0x100000, 0x20000000, 'usable'), (0x20000000, 0x20200000, 'reserved'),
             (0x20200000, 0x40200000, 'usable'), (0x40200000, 0x40400000, 'reserved'),
             (0x40400000, top, 'usable')]
    if mib == 1280:
        spans.append((top, 0x60400000, 'reserved'))
    records = [f'BIOS-e820: [mem 0x{a:016x}-0x{b-1:016x}] {kind}' for a, b, kind in spans]
    check([x for x in lines if x.startswith('BIOS-e820:')] == records, 'E820')
    ordered = [records[-1], f'last_pfn = {top >> 12:#x} max_arch_pfn = 0x400000000',
               f'RAMDISK: [mem {first:#x}-{top-1:#x}]',
               f'NODE_DATA(0) allocated [mem {first-0x2b000:#x}-{first-1:#x}]']
    check([x for x in lines if x.startswith(('last_pfn = ', 'RAMDISK:', 'NODE_DATA(0) allocated'))
           or x == records[-1]] == ordered, 'RAMDISK or page records')
    layout = ('hosted-layout=installed1280 installer-capable=0 ram-mib=1280 mapped=1342177280 '
              'e820-ram=1341784064 kernel=15128968 initrd=38792704 initrd-at=4df01000'
              if mib == 1280 else 'profile=16 ram-mib=1536 kernel=15128968 initrd=38792704')
    check([x for x in info if x.startswith(('profile=', 'hosted-layout='))] == [layout], 'host layout')
    check(info[0].endswith(' bzimage-bytes=15128968 bzimage-sha256='+KERNEL) and
          info[2] == ('native-kernel-zstd elf-bytes=66692624 elf-sha256='+ELF+
                      ' fixed-base=0000000001000000 entry=0000000001000090 loads=4'), 'kernel')
    samples = [x for x in info if x.startswith('runtime-stats ')]
    check(samples, 'missing accounting')
    before = total = calls = elapsed = 0
    for i, line in enumerate(samples):
        m = re.fullmatch(r'runtime-stats final=([01]) mode=reference elapsed-ns=(\d+) clock-valid=1 '
                         r'retired=(\d+) calls=(\d+) rip=([0-9a-f]{16}) results=(\d+) native-blocks=0 '
                         r'cache-hits=\d+ counter-overflow=0 status=6 accounting-fault=0', line)
        check(m is not None, 'accounting')
        final, ns, n, k, rip, results = m.groups()
        check((final == '1') == (i+1 == len(samples)) and int(ns) >= elapsed and
              calls < int(k) <= 64000 and k == results and total < int(n) <= budget and
              int(n)-total <= 8192*(int(k)-calls), 'counts')
        before, total, calls, elapsed = total, int(n), int(k), int(ns)
        if final == '0':
            check(4000000 <= total-before < 4008192, 'missing sample')
        else:
            check(total-before < 4008192, 'final gap')
    stop = [x for x in info if x.startswith('stop=')]
    check(total == budget and len(stop) == 1 and
          stop[0].startswith(f'stop=guest instruction budget exhausted rip={rip} retired={budget} ')
          and f' calls={calls} ' in stop[0], 'stop')
    memory = [x for x in lines if x.startswith('Memory: ')]
    avail, total_k, reserved = {1280: (1189520, 1310332, 120556),
                               1536: (1447044, 1572476, 125176)}[mib]
    record = (f'Memory: {avail}K/{total_k}K available (22528K kernel code, 4444K rwdata, '
              f'14472K rodata, 4948K init, 4756K bss, {reserved}K reserved, 0K cma-reserved)')
    check(memory == ([record] if budget == 256000000 else []), 'unexpected memory report')
    return dict(ram_mib=mib, e820_usable=sum(b-a for a,b,k in spans if k == 'usable'),
                initrd_page_start=hex(first), initrd_page_end=hex(top-1),
                samples=len(samples), retired=total, calls=calls, rip=rip, guest_memory=memory,
                stdout_sha256=digest(raw), stderr_sha256=digest(log))


def examine(root, budget):
    check(digest(read(root/'initrd-expanded', 38792704)) == INITRD, 'wrong expanded input')
    sub = root / f'reference-{budget // 1000000}M'
    return [inspect(read(sub/f'{n}.stdout'), read(sub/f'{n}.stderr'), n, budget)
            for n in (1280, 1536)]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--budget', choices=[64000000, 256000000], type=int, required=True)
    args = parser.parse_args()
    print(json.dumps(examine(args.root, args.budget), indent=2))
