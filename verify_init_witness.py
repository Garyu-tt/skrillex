#!/usr/bin/env python3
"""Check the pinned test init and separate guest launch from kernel announcements."""
import argparse, gzip, hashlib, re, struct
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument('archive',type=Path)
p.add_argument('serial',type=Path)
p.add_argument('--expect',choices=['confirmed','not-confirmed'])
args=p.parse_args()
raw=args.archive.read_bytes()
assert hashlib.sha256(raw).hexdigest()=='b16de6eb52651e62bd363383c1e5f6d7bc33f9386ee83050fe31d886b6eec85d'
cpio=gzip.decompress(raw)
elf=b''
offset=0
while offset+110<=len(cpio):
    header=cpio[offset:offset+110]
    assert header[:6]==b'070701'
    n=int(header[94:102],16); size=int(header[54:62],16)
    name=cpio[offset+110:offset+110+n]
    base=(offset+110+n+3)&~3
    assert 0<n and base+size<=len(cpio)
    if name==b'init\0':
        assert not elf
        elf=cpio[base:base+size]
    if name==b'TRAILER!!!\0': break
    offset=(base+size+3)&~3
assert elf[:6]==b'\x7fELF\x02\x01'
entry,phoff=struct.unpack_from('<QQ',elf,24)
phentsize,phnum=struct.unpack_from('<HH',elf,54)
assert struct.unpack_from('<H',elf,18)[0]==62 and phentsize==56
for i in range(phnum):
    kind,flags,off,va,_,amount,_,_=struct.unpack_from('<IIQQQQQQ',elf,phoff+i*phentsize)
    if kind==1 and flags&1 and va<=entry<va+amount:
        print('x86-64 /init entry',hex(entry),'bytes',elf[off+entry-va:off+entry-va+20].hex())
        break
else: raise SystemExit('No executable /init entry')
assert b'SKRILLEX_INIT_OK\n' in elf
lines=args.serial.read_bytes().replace(b'\r\n',b'\n').splitlines()
announce=[v for v in lines if re.search(rb'Run /init as init process',v)]
exact=lines.count(b'SKRILLEX_INIT_OK')
status='confirmed' if exact == 1 else 'not-confirmed'
print('kernel announcements',len(announce),'exact guest markers',exact,'status',status)
if args.expect and args.expect!=status: raise SystemExit(1)
