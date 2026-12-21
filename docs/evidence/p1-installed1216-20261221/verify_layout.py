#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify two archived, diskless AMD64 reference boots without invoking a runner."""
import argparse
import hashlib
import json
from pathlib import Path
import re

KERNEL = 'fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be'
PAYLOAD = '2796fd00258cb50d4c5c29dcec6d74f5a856fa76e81be9bbfef51d182e3fc350'
ELF = 'f883f62f6ac4bc06f4e295f74f16fccf10eece84c249aee772b4297a70ddf390'
INITRD = 'fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874'
COMMAND = ('console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr maxcpus=1 '
           'root=UUID=8f40a6a7-43c6-40df-8fe1-000000000002 ro rootwait '
           'systemd.unit=graphical.target nolapic noapic acpi=off hpet=disable')
LOADS = ((2097152,0x1000000,37885304,5),(41943040,0x3600000,4689920,6),
         (48234496,0x3a79000,229376,6),(48959488,0x3ab1000,16052224,7))
KERNEL_BYTES, INITRD_BYTES = 15128968, 38792704
LIMITS = {64000000:32768, 256000000:64000}
MIB, PAGE, SLICE, PROGRESS = 1 << 20, 4096, 8192, 4000000
LAYOUTS = (1216,1280)
HEX = '[0-9a-f]{16}'
U = r'(?:0|[1-9][0-9]{0,19})'
STATS = re.compile(
    rf'runtime-stats final=([01]) mode=reference elapsed-ns=({U}) clock-valid=1 '
    rf'retired=({U}) calls=({U}) rip=({HEX}) results=({U}) native-blocks=0 '
    rf'cache-hits=({U}) counter-overflow=0 status=6 accounting-fault=0')
MEMORY = re.compile(
    rf'Memory: ({U})K/({U})K available \(22528K kernel code, 4444K rwdata, '
    rf'14472K rodata, 4948K init, 4756K bss, ({U})K reserved, 0K cma-reserved\)')


def check(ok,why):
    if not ok:
        raise ValueError(why)


def digest(b):
    return hashlib.sha256(b).hexdigest()


def read(path,limit=1 << 20):
    check(not path.is_symlink() and path.is_file() and 0<path.stat().st_size<=limit,'input')
    with path.open('rb') as f:
        data=f.read(limit+1)
    check(0<len(data)<=limit,'length')
    return data


def sealed(path,size,expected):
    check(not path.is_symlink() and path.is_file() and path.stat().st_size==size,'input size')
    h=hashlib.sha256()
    with path.open('rb') as f:
        remaining=size
        while remaining:
            data=f.read(min(remaining,MIB))
            check(data,'short input')
            h.update(data)
            remaining-=len(data)
        check(not f.read(1) and h.hexdigest()==expected,'input digest')


def placement(mib):
    check(type(mib) is int and mib in LAYOUTS,'unsupported layout')
    top=(mib+4)*MIB
    first=top-((INITRD_BYTES+PAGE-1)&-PAGE)
    node=first-0x2b000
    spans=((0,0xa0000,'usable'),(0xa0000,0x100000,'reserved'),
           (0x100000,0x20000000,'usable'),(0x20000000,0x20200000,'reserved'),
           (0x20200000,0x40200000,'usable'),(0x40200000,0x40400000,'reserved'),
           (0x40400000,top,'usable'),(top,0x60400000,'reserved'))
    usable=sum(b-a for a,b,kind in spans if kind=='usable')
    check(top-first-INITRD_BYTES==512 and node>=0x40400000 and usable==mib*MIB-0x60000,
          'inconsistent placement')
    return spans,usable,top,first,node


def guest(raw,mib,budget):
    spans,usable,top,first,node=placement(mib)
    check(b'\0' not in raw and not re.search(rb'panic|Oops:|BUG:|Call Trace:',raw,re.I),'guest fault')
    rows=[re.sub(r'^\[\s*\d+\.\d+\] ', '', x) for x in raw.decode('ascii').splitlines()]
    linux=[x for x in rows if x.startswith('Linux version ')]
    check(len(linux)==1 and linux[0].startswith('Linux version 6.8.0-151-generic '),'guest version')
    records=[f'BIOS-e820: [mem 0x{a:016x}-0x{b-1:016x}] {kind}' for a,b,kind in spans]
    wanted=[linux[0],'Command line: '+COMMAND,*records,
            f'last_pfn = {top >> 12:#x} max_arch_pfn = 0x400000000',
            f'RAMDISK: [mem {first:#x}-{top-1:#x}]',
            f'NODE_DATA(0) allocated [mem {node:#x}-{first-1:#x}]']
    keys=('Linux version ','Command line:','BIOS-e820:','last_pfn = ','RAMDISK:','NODE_DATA(')
    check([x for x in rows if x.startswith(keys)]==wanted,'guest command, E820, PFN, RAMDISK or node')
    memory=[x for x in rows if x.startswith('Memory:')]
    check(len(memory)==1 or (not memory and budget==64000000),'missing or repeated Memory')
    values=None
    if memory:
        m=MEMORY.fullmatch(memory[0])
        check(m and rows.index(memory[0])>rows.index(wanted[-1]),'Memory record')
        avail,total,reserved=map(int,m.groups())
        # Both published AMD64 controls report one fewer page than BIOS usable
        # and a further 256 KiB outside the displayed available+reserved sum.
        check(total==usable//1024-4 and avail+reserved+256==total and
              min(avail,reserved)>0 and all(n%4==0 for n in (avail,total,reserved)),'Memory accounting')
        if mib==1280:
            check((avail,total,reserved)==(1189520,1310332,120556),'1280 baseline Memory')
        values=dict(available=avail,total=total,reserved=reserved)
    return dict(ram_mib=mib,mapped_bytes=mib*MIB,e820_usable=usable,
                reserved_tail=[hex(top),'0x603fffff'],last_pfn=hex(top>>12),
                initrd_page_start=hex(first),initrd_page_end=hex(top-1),
                node_data_start=hex(node),node_data_end=hex(first-1),
                guest_memory=memory,memory_kib=values)


def host_header(info,mib):
    _,usable,_,first,_=placement(mib)
    check(len(info)>=8,'short host header')
    version=re.fullmatch(r'native-kernel-zstd library=([0-9]+\.[0-9]+\.[0-9]+) '
                         f'bzimage-bytes={KERNEL_BYTES} bzimage-sha256={KERNEL}',info[0])
    check(version,'kernel digest')
    expected=[
        'native-kernel-zstd payload-offset=21196 payload-bytes=14891027 '
        f'payload-sha256={PAYLOAD} frame-bytes=14891023 trailer-bytes=4',
        f'native-kernel-zstd elf-bytes=66692624 elf-sha256={ELF} '
        'fixed-base=0000000001000000 entry=0000000001000090 loads=4',
        f'hosted-layout=installed{mib} installer-capable=0 ram-mib={mib} mapped={mib*MIB} '
        f'e820-ram={usable} kernel={KERNEL_BYTES} initrd={INITRD_BYTES} initrd-at={first:08x}']
    expected.extend(f'native-kernel-zstd load={i} file-offset={off} physical={at:016x} '
                    f'file-bytes={size} memory-bytes={size} flags={flags}'
                    for i,(off,at,size,flags) in enumerate(LOADS))
    check(info[1:8]==expected,'payload, ELF, hosted layout or load plan')
    return version[1]


def accounting(log,mib,budget):
    check(log.endswith(b'\n') and b'\r' not in log and b'\0' not in log,'truncated host stream')
    rows=log[:-1].decode('ascii').split('\n')
    version=host_header(rows,mib)
    pos=8
    total=calls=elapsed=hits=0
    count=budget//PROGRESS
    for i in range(count):
        final=i==count-1
        pos+=int(not final)
        match=STATS.fullmatch(rows[pos]) if pos<len(rows) else None
        check(match is not None,'missing or invalid reference sample')
        flag,ns,n,k,rip,results,cache=match.groups()
        ns,n,k,cache=map(int,(ns,n,k,cache))
        check(int(flag)==int(final) and elapsed<=ns<1<<64 and hits<=cache<1<<64 and
              calls<k<=LIMITS[budget] and k==int(results) and total<n<=budget and
              n-total<=SLICE*(k-calls),'runner accounting')
        if not final:
            check(rows[pos-1]==f'progress retired={n} calls={k} rip={rip}' and
                  PROGRESS<=n-total<PROGRESS+SLICE,'progress record')
        else:
            check(n==budget and n-total<PROGRESS,'final retired count')
        elapsed,total,calls,hits=ns,n,k,cache
        pos+=1
    check(pos+5<=len(rows),'incomplete stop')
    stop=re.fullmatch(f'stop=guest instruction budget exhausted rip={rip} retired={budget} '
                      rf'opcode=[0-9a-f]{{1,8}} memory={HEX} port=[0-9a-f]{{4}} calls={calls} rcx=({HEX})',
                      rows[pos])
    check(stop,'runner stop or budget mismatch')
    pos+=1
    # Validate exactly four final GPR rows, without emitting any register dump.
    for i,names in enumerate(('rax rcx rdx rbx','rsp rbp rsi rdi','r8 r9 r10 r11','r12 r13 r14 r15')):
        pattern='guest-gpr'+''.join(f' {name}=({HEX})' for name in names.split())
        row=re.fullmatch(pattern,rows[pos])
        check(row and (i or row[2]==stop[1]),'register trailer')
        pos+=1
    if pos<len(rows):
        check(pos+1==len(rows) and re.fullmatch(
            rf'hlt pending-wakes={U} pit-wakes={U} rtc-wakes={U} idle-ticks={U}',rows[pos]),
            'unexpected host input, device or trailer')
    return dict(samples=count,retired=total,calls=calls,rip=rip,zstd_library=version)


def inspect(raw,log,mib,budget,rc):
    check(type(budget) is int and budget in LIMITS and type(rc) is bytes and rc==b'3\n','budget or rc')
    return dict(**guest(raw,mib,budget),**accounting(log,mib,budget),rc=3,
                stdout_sha256=digest(raw),stderr_sha256=digest(log))


def pair(small,base):
    check((small['ram_mib'],base['ram_mib'])==LAYOUTS and small['retired']==base['retired']
          and small['zstd_library']==base['zstd_library'],'profile pair')
    check(base['e820_usable']-small['e820_usable']==64*MIB
          and int(base['last_pfn'],16)-int(small['last_pfn'],16)==0x4000
          and all(int(base[k],16)-int(small[k],16)==64*MIB for k in
                  ('initrd_page_start','initrd_page_end','node_data_start','node_data_end')),
          'profile delta')
    return [small,base]


def examine(root,budget=64000000,*,initrd=None,kernel=None):
    check(type(budget) is int and budget in LIMITS,'budget')
    sub=root/f'reference-{budget // 1000000}M'
    check(root.is_dir() and not root.is_symlink() and sub.is_dir() and not sub.is_symlink(),'directory')
    sealed(root/'initrd-expanded' if initrd is None else initrd,INITRD_BYTES,INITRD)
    if kernel is not None:
        sealed(kernel,KERNEL_BYTES,KERNEL)
    return pair(*(inspect(read(sub/f'{n}.stdout'),read(sub/f'{n}.stderr'),n,budget,read(sub/f'{n}.rc',8))
                  for n in LAYOUTS))


def main():
    parser=argparse.ArgumentParser(description=__doc__,allow_abbrev=False)
    parser.add_argument('root',type=Path)
    parser.add_argument('--budget',type=int,choices=list(LIMITS),default=64000000)
    parser.add_argument('--kernel',type=Path,help='also verify the original bzImage file')
    parser.add_argument('--initrd',type=Path,help='default ROOT/initrd-expanded')
    args=parser.parse_args()
    try:
        out=examine(args.root,args.budget,initrd=args.initrd,kernel=args.kernel)
    except (OSError,ValueError,TypeError,IndexError,OverflowError) as err:
        # Do not publish host paths, byte snippets or unexpected transcript contents.
        reason=str(err) if type(err) is ValueError and re.fullmatch('[a-zA-Z0-9 ,]+',str(err)) else type(err).__name__
        print(json.dumps(dict(verified=False,reason=reason)))
        return 2
    print(json.dumps(out,indent=2))
    return 0


if __name__=='__main__':
    raise SystemExit(main())
