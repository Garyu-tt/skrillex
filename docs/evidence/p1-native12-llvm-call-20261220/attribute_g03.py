#!/usr/bin/env python3
"""Offline G03 attribution on the exact read-only ext4 and newc inputs.

Only the Python standard library is needed. No mounting, extraction or execution.
The first pass covers every ext4 block irrespective of inode, owner or file type.
The second walks allocated inodes, reconstructs nested extents, checks all ELF
files at every byte for the recovered window and resolves the matching object.
"""
import argparse
from collections import Counter
import hashlib
import json
import mmap
from pathlib import Path
import struct
import uuid

DISK = '32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202'
CPIO = '4b73e7e01cb10f5cb97404595df34eda785f2cd8ed673e85ed40cfae93b465b3'
RIP = 0x7017dc2bf65b
TARGET = 'ad86eedd32bd54b20b2e5436c94322f19cc332bc00638705c9e2f7ab2895b362'
PAGE, WIDTH = 4096, 15
LOW = RIP % PAGE
MAGIC = b'\x7fELF'


def check(ok, why):
    if not ok:
        raise ValueError(why)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def u16(buf, pos):
    return struct.unpack_from('<H', buf, pos)[0]


def u32(buf, pos):
    return struct.unpack_from('<I', buf, pos)[0]


def extents(data, node, depth=None):
    magic, count, cap, level = struct.unpack_from('<4H', node)
    check(magic == 0xf30a and count <= cap <= (len(node)-12)//12 and level < 6,
          'extent header')
    check(depth is None or level == depth, 'extent level')
    for i in range(count):
        pos = 12 + i*12
        if level:
            child = u32(node, pos+4) + (u16(node, pos+8) << 32)
            check(0 < child < len(data)//PAGE, 'extent index')
            yield from extents(data, data[child*PAGE:(child+1)*PAGE], level-1)
        else:
            logical, size, high, low = struct.unpack_from('<IHHI', node, pos)
            block = low + (high << 32)
            check(size and block, 'empty extent')
            if size > 32768:  # unwritten extents read as zeros
                continue
            check(block + size <= len(data)//PAGE, 'extent bounds')
            yield logical, block, size


def inode_files(data, stats):
    sb = data[1024:2048]
    check(u16(sb, 56) == 0xef53 and 1024 << u32(sb, 24) == PAGE, 'ext4 geometry')
    check(u32(sb, 4)*PAGE == len(data) and u32(sb, 96) == 0x22c2, 'ext4 features')
    stats['uuid'] = str(uuid.UUID(bytes=sb[104:120]))
    count, ipg, stride, ds = u32(sb, 0), u32(sb, 40), u16(sb, 88), u16(sb, 254)
    check((count, ipg, stride, ds) == (196608, 8192, 256, 64), 'inode layout')
    used = 0
    for group in range(count//ipg):
        g = data[PAGE+group*ds:PAGE+(group+1)*ds]
        if u16(g, 18) & 1:  # EXT2_BG_INODE_UNINIT
            check(u16(g, 14) == ipg, 'uninitialized inode count')
            continue
        bitmap = (u32(g, 4) + (u32(g, 36) << 32))*PAGE
        table = (u32(g, 8) + (u32(g, 40) << 32))*PAGE
        bits = data[bitmap:bitmap+ipg//8]
        check(sum(x.bit_count() for x in bits) == ipg-u16(g, 14), 'inode bitmap count')
        for n in range(ipg):
            if not bits[n//8] & (1 << (n%8)):
                continue
            used += 1
            ino = group*ipg+n+1
            start = table+n*stride
            record = data[start:start+stride]
            kind = u16(record, 0) & 0xf000
            size = u32(record, 4) + (u32(record, 108) << 32)
            if kind not in (0x4000, 0x8000) or (ino != 2 and ino < u32(sb, 84)):
                continue
            if size:
                check(u32(record, 32) & 0x80000, 'nonextent inode '+str(ino))
            spans = list(extents(data, record[40:100])) if size else []
            yield ino, kind, size, spans
    check(used == count-u32(sb, 16), 'allocated inode count')
    stats['allocated_inodes'] = used


def materialize(data, size, spans):
    out = bytearray(size)
    end = 0
    for first, block, n in spans:
        base = first*PAGE
        check(base >= end, 'overlapping extents')
        if base >= size:
            continue
        end = min(size, (first+n)*PAGE)
        out[base:end] = data[block*PAGE:block*PAGE+end-base]
    return out


def directory(raw):
    for base in range(0, len(raw), PAGE):
        pos = base
        while pos < base + PAGE:
            child, length, n = struct.unpack_from('<IHB', raw, pos)
            check(8+n <= length <= base+PAGE-pos and length % 4 == 0, 'directory record')
            if child:
                name = bytes(raw[pos+8:pos+8+n])
                if name not in (b'.', b'..'):
                    yield child, name.decode('utf-8', 'surrogateescape')
            pos += length


def newc(blob, stats):
    i = groups = 0
    while i < len(blob):
        if blob[i] == 0:
            i += 1
            continue
        check(blob[i:i+6] == b'070701', 'newc header')
        fields = [int(blob[i+6+n*8:i+14+n*8], 16) for n in range(13)]
        mode, size, namesize = fields[1], fields[6], fields[11]
        name = blob[i+110:i+109+namesize].decode('utf-8', 'surrogateescape')
        start = (i+110+namesize+3) & ~3
        i = (start+size+3) & ~3
        check(i <= len(blob), 'newc member bounds')
        if name == 'TRAILER!!!':
            groups += 1
        elif mode & 0xf000 == 0x8000:
            yield name, blob[start:start+size]
    stats['newc_archives'] = groups


def occurrences(data, needle):
    pos = 0
    while (hit := data.find(needle, pos)) >= 0:
        yield hit
        pos = hit+1


def scan_elf(blob, needle, stats):
    stats['elf_files'] += 1
    stats['elf_bytes'] += len(blob)
    stats['elf_page_candidates'] += len(range(LOW, len(blob)-WIDTH+1, PAGE))
    if blob[4:6] == b'\x02\x01' and u16(blob, 18) == 62 and u16(blob, 16) in (2, 3):
        stats['amd64_exec_or_dyn'] += 1
        for flags, off, va, length in executable_loads(blob):
            check(va % PAGE == off % PAGE, 'unexpected load page congruence')
            stats['executable_pt_loads'] += 1
            stats['executable_windows'] += len(range(off+(LOW-off)%PAGE, off+length-WIDTH+1, PAGE))
    return list(occurrences(blob, needle))


def executable_loads(blob):
    ph = struct.unpack_from('<Q', blob, 32)[0]
    check(u16(blob, 54) == 56, 'phdr size')
    for i in range(u16(blob, 56)):
        kind, flags, off, va, _, length, _, _ = struct.unpack_from('<II6Q', blob, ph+i*56)
        if kind == 1 and flags & 1:
            check(off+length <= len(blob), 'load bounds')
            yield flags, off, va, length


def describe_elf(blob, off):
    mappings = [(flags, fo, va, n) for flags, fo, va, n in executable_loads(blob)
                if fo <= off and off+WIDTH <= fo+n]
    check(len(mappings) == 1, 'unique executable PT_LOAD')
    flags, fo, va, length = mappings[0]
    addr = va+off-fo
    bias = RIP-addr
    check(bias % PAGE == 0, 'load bias alignment')
    sh = struct.unpack_from('<Q', blob, 40)[0]
    check(u16(blob, 58) == 64, 'shdr size')
    sections = [struct.unpack_from('<II4QIIQQ', blob, sh+i*64) for i in range(u16(blob, 60))]

    def name(index, rel):
        pos = sections[index][4]+rel
        return bytes(blob[pos:blob.index(0, pos)]).decode('utf-8')

    def secname(s):
        return name(u16(blob, 62), s[0])

    def containing(v):
        return next(s for s in sections if s[2] & 2 and s[3] <= v < s[3]+s[5])

    def symbol(tab, i):
        p = tab[4]+i*tab[9]
        return name(tab[6], u32(blob, p))

    note = next(s for s in sections if secname(s) == '.note.gnu.build-id')
    pos = note[4]
    check(blob[pos+12:pos+16] == b'GNU\0' and u32(blob, pos+8) == 3, 'build ID')
    build_id = blob[pos+16:pos+16+u32(blob, pos+4)].hex()
    result = {'file_bytes': len(blob), 'file_sha256': sha(blob), 'build_id': build_id,
              'file_offset': hex(off), 'section': secname(containing(addr)),
              'rx_pt_load': {'flags': flags, 'offset': hex(fo), 'vaddr': hex(va),
                             'filesz': hex(length)},
              'elf_vaddr': hex(addr), 'inferred_load_bias': hex(bias),
              'window_hex': blob[off:off+WIDTH].hex(), 'preceding_8_hex': blob[off-8:off].hex(),
              'covering_function_symbols': []}
    for sec in sections:
        if sec[1] not in (2, 11):
            continue
        for i in range(sec[5]//sec[9]):
            p = sec[4]+i*sec[9]
            value, size = struct.unpack_from('<QQ', blob, p+8)
            if blob[p+4] & 15 == 2 and value <= addr < value+size:
                result['covering_function_symbols'].append(
                    {'name': symbol(sec, i), 'start': hex(value), 'offset': hex(addr-value)})
    check(blob[off:off+4] == bytes.fromhex('666648e8'), 'unexpected opcode')
    disp = struct.unpack_from('<i', blob, off+4)[0]
    dest = addr+8+disp
    sec = containing(dest)
    p = sec[4]+dest-sec[3]
    check(secname(sec) == '.plt' and blob[p:p+2] == b'\xff\x25', 'PLT stub')
    got = dest+6+struct.unpack_from('<i', blob, p+2)[0]
    relocations = []
    for sec in sections:
        if sec[1] == 4:
            for i in range(sec[4], sec[4]+sec[5], sec[9]):
                loc, info = struct.unpack_from('<QQ', blob, i)
                if loc == got:
                    relocations.append({'section': secname(sec), 'type': info & 0xffffffff,
                                        'symbol': symbol(sections[sec[6]], info >> 32)})
    check(len(relocations) == 1 and relocations[0]['type'] == 7, 'PLT relocation')
    result['instruction'] = {'mnemonic': 'call rel32', 'bytes': blob[off:off+8].hex(),
        'length': 8, 'displacement': disp, 'return_rip': hex(RIP+8), 'plt_elf_vaddr': hex(dest),
        'inferred_plt_rip': hex(dest+bias), 'plt_stub_hex': blob[p:p+16].hex(),
        'got_elf_vaddr': hex(got), 'relocation': relocations[0]}
    return result


def audit(data, cpio):
    check(len(data) == 3221225472 and sha(data) == DISK, 'original ext4 digest')
    check(len(cpio) == 9015808 and sha(cpio) == CPIO, 'original newc digest')
    check(LOW+WIDTH <= PAGE and sha(bytes(WIDTH)) != TARGET, 'single-page nonzero window')
    positions = [pos for pos in range(LOW, len(data), PAGE)
                 if sha(data[pos:pos+WIDTH]) == TARGET]
    check(len(positions) == 1, 'raw image window uniqueness')
    physical = positions[0]
    needle = data[physical:physical+WIDTH]
    disk, initrd = Counter(), Counter()
    directories = {}
    owners = []
    hits = []
    result = None
    for ino, kind, size, spans in inode_files(data, disk):
        if kind == 0x4000:
            disk['directories'] += 1
            directories[ino] = list(directory(materialize(data, size, spans)))
            continue
        disk['regular_files'] += 1
        for logical, block, count in spans:
            if block <= physical//PAGE < block+count:
                owners.append((ino, physical+(logical-block)*PAGE))
        if not spans or spans[0][0] != 0 or size < 4:
            continue
        pos = spans[0][1]*PAGE
        if data[pos:pos+4] != MAGIC:
            continue
        blob = materialize(data, size, spans)
        for off in scan_elf(blob, needle, disk):
            hits.append((ino, off))
            result = describe_elf(blob, off)
    check(len(hits) == 1 and hits == owners, 'ELF and disk owner consistency')
    inode, off = hits[0]
    disk['all_offset_exact_byte_hits'] = len(hits)
    result['inode'] = inode
    paths = []
    pending = [(2, '')]
    visited = set()
    while pending:
        parent, current = pending.pop()
        check(parent not in visited, 'directory cycle')
        visited.add(parent)
        for child, entry in directories[parent]:
            path = current+'/'+entry
            if child in directories:
                pending.append((child, path))
            if child == inode:
                paths.append(path)
    check(len(visited) == len(directories) and len(paths) == 1, 'path reconstruction')
    result['path'] = paths[0]
    initrd['all_offset_exact_byte_hits'] = 0
    initrd['aligned_hash_hits'] = 0
    for _, blob in newc(cpio, initrd):
        initrd['regular_members'] += 1
        if blob.startswith(MAGIC):
            initrd['all_offset_exact_byte_hits'] += len(scan_elf(blob, needle, initrd))
            initrd['aligned_hash_hits'] += sum(sha(blob[i:i+WIDTH]) == TARGET
                                               for i in range(LOW, len(blob)-WIDTH+1, PAGE))
    check(not initrd['aligned_hash_hits'] and not initrd['all_offset_exact_byte_hits'],
          'unexpected initramfs match')
    return {'schema': 'g03-offline-elf-attribution-v1', 'rip': f'{RIP:016x}',
            'fingerprint_sha256': TARGET, 'window_bytes': WIDTH,
            'ext4': {'sha256': DISK, 'bytes': len(data), 'page_bytes': PAGE, 'page_offset': hex(LOW),
                     'raw_windows_hashed': len(data)//PAGE, 'aligned_hash_hits': len(positions),
                     'raw_hit_offset': hex(physical), 'raw_hit_block': physical//PAGE, **disk},
            'initramfs': {'sha256': CPIO, 'bytes': len(cpio), **initrd}, 'match': result,
            'scope': 'Every ext4 block at RIP mod 4096, then exact byte search at all offsets '
                     'in every reconstructed regular ELF inode and every newc ELF member. '
                     'No runtime maps supplied. Load bias and runtime PLT address are inferred.',
            'guest_execution': False, 'mounted': False, 'writes_to_input': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('ext4', type=Path)
    parser.add_argument('initramfs', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    before = args.ext4.stat()
    with args.ext4.open('rb') as src, mmap.mmap(src.fileno(), 0, access=mmap.ACCESS_READ) as data:
        report = audit(data, args.initramfs.read_bytes())
    after = args.ext4.stat()
    check((before.st_size, before.st_ino, before.st_mtime_ns) ==
          (after.st_size, after.st_ino, after.st_mtime_ns), 'disk identity changed')
    payload = (json.dumps(report, indent=2)+'\n').encode()
    with args.output.open('xb') as out:
        out.write(payload)
    print(payload.decode(), end='')


if __name__ == '__main__':
    main()
