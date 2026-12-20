#!/usr/bin/env python3
"""Attribute the G04 instruction from the sealed stock image and initramfs offline."""
import argparse
from collections import Counter
import json
import mmap
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent.parent/'p1-native12-llvm-call-20261220'))
from attribute_g03 import (DISK, CPIO, PAGE, MAGIC, check, sha, inode_files, directory,
                           materialize, executable_loads, newc, occurrences, u16, u32)

RIP = 0x7a22bce1a990
TARGET = '1212c1a720fc14bb521b66eaf0644b2f206c3983cf1c2961753e229880545143'
WIDTH = 15
LOW = RIP % PAGE
GALLIUM = '/usr/lib/x86_64-linux-gnu/libgallium-25.2.8-0ubuntu0.24.04.5.so'
OBJECT = '74a08df4f8e63b67f7500e996072a0d8f6c16359d0c04b10de765f8c6acb87dc'


def inspect(blob, off):
    check(sha(blob) == OBJECT and off == 0xc1a990, 'unexpected owner')
    rx = [(flags, fo, va, length) for flags,fo,va,length in executable_loads(blob)
          if fo <= off and off+WIDTH <= fo+length]
    check(len(rx) == 1, 'unique executable mapping')
    flags, fo, va, length = rx[0]
    vaddr = va+off-fo
    check((RIP-vaddr) % PAGE == 0, 'load bias alignment')
    sh = struct.unpack_from('<Q', blob, 40)[0]
    check(u16(blob, 58) == 64, 'section header size')
    sections = [struct.unpack_from('<II4QIIQQ', blob, sh+i*64) for i in range(u16(blob, 60))]
    strings = sections[u16(blob, 62)][4]
    def name(s):
        start = strings+s[0]
        return bytes(blob[start:blob.index(0, start)]).decode()
    text = [s for s in sections if name(s) == '.text']
    check(len(text) == 1 and text[0][4] <= off and off+0x27 <= text[0][4]+text[0][5], 'text')
    note = next(s for s in sections if name(s) == '.note.gnu.build-id')
    at = note[4]
    check(blob[at+12:at+16] == b'GNU\0' and u32(blob, at+8) == 3, 'ELF build id')
    build_id = blob[at+16:at+16+u32(blob, at+4)].hex()
    check(blob[off:off+7].hex() == '0f13833c020000' and
          blob[off+32:off+39].hex() == '0f138350020000', 'MOVLPS stores')
    return dict(path=GALLIUM, file_sha256=OBJECT, file_bytes=len(blob), build_id=build_id,
                section='.text', file_offset=hex(off), elf_vaddr=hex(vaddr),
                inferred_load_bias=hex(RIP-vaddr), window_hex=blob[off:off+WIDTH].hex(),
                rx_pt_load=dict(flags=flags, offset=hex(fo), vaddr=hex(va), filesz=hex(length)),
                first_instruction='movlps [rbx+0x23c], xmm0', fallthrough=hex(RIP+7),
                second_store_file_offset=hex(off+32), second_execution_observed=False)


def audit(data, cpio):
    check(len(data) == 3221225472 and sha(data) == DISK, 'stock disk')
    check(len(cpio) == 9015808 and sha(cpio) == CPIO, 'stock G02 diagnostics')
    check(LOW+WIDTH <= PAGE and sha(bytes(WIDTH)) != TARGET, 'single-page nonzero window')
    found = [i for i in range(LOW, len(data), PAGE) if sha(data[i:i+WIDTH]) == TARGET]
    check(len(found) == 1, 'unique raw page window')
    pos = found[0]
    window = data[pos:pos+WIDTH]
    disk, initrd = Counter(), Counter()
    dirs, owners, matches = {}, [], []
    for ino, kind, size, spans in inode_files(data, disk):
        if kind == 0x4000:
            dirs[ino] = list(directory(materialize(data, size, spans)))
            continue
        disk['regular_files'] += 1
        for logical, block, count in spans:
            if block <= pos//PAGE < block+count:
                owners.append((ino, pos+(logical-block)*PAGE))
        if not spans or spans[0][0] or size < 4:
            continue
        i = spans[0][1]*PAGE
        if data[i:i+4] != MAGIC:
            continue
        blob = materialize(data,size,spans)
        disk['elf_files'] += 1
        for off in occurrences(blob,window):
            matches.append((ino,off))
            result = inspect(blob,off)
    check(len(matches) == 1 and owners == matches, 'file and physical extents')
    inode = owners[0][0]
    paths, seen, pending = [], set(), [(2, '')]
    while pending:
        parent, stem = pending.pop()
        check(parent not in seen, 'directory cycle')
        seen.add(parent)
        for child, entry in dirs[parent]:
            path = stem+'/'+entry
            if child in dirs:
                pending.append((child,path))
            if child == inode:
                paths.append(path)
    check(len(seen) == len(dirs) and paths == [GALLIUM], 'unique stock path')
    for _, blob in newc(cpio,initrd):
        if blob.startswith(MAGIC):
            initrd['elf_files'] += 1
            check(window not in blob, 'duplicate in initramfs')
    check((disk['elf_files'],initrd['elf_files']) == (2748,20), 'ELF inventory')
    return dict(schema='g04-stock-movlps-v1', rip=f'{RIP:016x}', fingerprint_sha256=TARGET,
                window_bytes=WIDTH, disk_sha256=DISK, initramfs_sha256=CPIO,
                page_candidates=len(data)//PAGE, raw_hit_offset=hex(pos), disk_elfs=disk['elf_files'],
                initramfs_elfs=initrd['elf_files'], exact_elf_hits=len(matches), inode=inode,
                guest_execution=False, runtime_maps_supplied=False, match=result)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('disk', type=Path)
    p.add_argument('initramfs', type=Path)
    a = p.parse_args()
    with a.disk.open('rb') as f, mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as data:
        before = a.disk.stat()
        result = audit(data,a.initramfs.read_bytes())
        after = a.disk.stat()
        check((before.st_ino,before.st_size,before.st_mtime_ns) ==
              (after.st_ino,after.st_size,after.st_mtime_ns), 'disk changed')
    print(json.dumps(result, indent=2))
