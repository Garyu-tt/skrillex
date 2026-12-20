#!/usr/bin/env python3
"""Reproduce the installed1280 stock disk layout without linking or executing a guest."""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
SK = HERE.parents[1]
EX = Path(os.environ.get('EXOBOOT', str(SK.parent / 'exoboot'))).resolve()
L = SK / 'tools/linux'
PAGE, CHUNK, MIB = 4096, 65536, 1048576
ROOT, BASE, CAP = 3*1024*MIB, 682305938, 128*MIB
PINS = '90aa35d101ad02d82e9fa441ab98b83db0c23789d1232f18b9cbf3caa58e73ab'


def check(condition, name):
    if not condition:
        raise ValueError('review ' + name)


def sources():
    listing = (HERE / 'SOURCES.sha256').read_bytes()
    check(sha256(listing).hexdigest() == PINS, 'manifest')
    src = {}
    for row in listing.decode().splitlines():
        expected, path = row.split('  ')
        root = {'../../skrillex': SK, '../../exoboot': EX}
        parts = path.split('/', 3)
        check(len(parts) == 4 and '/'.join(parts[:3]) in root, 'source path')
        raw = (root['/'.join(parts[:3])] / parts[3]).read_bytes()
        check(sha256(raw).hexdigest() == expected, path)
        src[Path(path).name] = raw.decode()
    return src


def probe():
    """Measure declaring C types and static stack frames, without linking."""
    with TemporaryDirectory() as tmp:
        def run(*cmd):
            return subprocess.check_output(cmd, cwd=tmp, text=True, timeout=30,
                                           env=dict(os.environ, TMPDIR=tmp, LC_ALL='C'))
        flags = ['-std=c11', '-O2', '-Werror', '-Wall', '-Wextra', '-DSKR_REPLAY_KERNEL_ZSTD',
                 '-DSKR_REPLAY_INSTALLED1280', '-I'+str(L), '-I'+str(SK/'include')]
        abi = HERE/'abi_probe.c'
        cc = 'aarch64-linux-gnu-gcc'
        def widths(nm, obj):
            symbols = run(nm, '-S', '--radix=d', obj)
            return {k:int(v) for v,k in re.findall(r'^[0-9]+ +([0-9]+) B layout_(\w+)$', symbols, re.M)}
        run('cc', *flags, '-c', abi, '-o', 'host.o')
        host = widths('nm', 'host.o')
        stack = {}
        for unit in (abi, L/'replay_disk.c', SK/'source/virtio_split.c',
                     SK/'source/virtio_block.c', SK/'source/virtio_mmio.c'):
            run(cc, *flags, '-mcpu=cortex-a57', '-mno-outline-atomics', '-fstack-usage',
                '-idirafter', '/usr/include', '-c', unit, '-o', unit.stem+'.o')
            frames = (Path(tmp)/(unit.stem+'.su')).read_text().splitlines()
            check(frames and all(line.endswith('\tstatic') for line in frames), 'stack class')
            stack[unit.stem] = sum(int(line.split('\t')[-2]) for line in frames)
        arm = widths('aarch64-linux-gnu-nm', 'abi_probe.o')
        return dict(arm64=arm, host_disk_struct=host['disk'], stack_frame_sums=stack,
                    compiler=run(cc, '--version').splitlines()[0],
                    header_sha256=sha256(Path('/usr/include/zstd.h').read_bytes()).hexdigest())


def pages(n):
    return (n + PAGE-1)//PAGE


def span(n):
    # A heap or stack payload can start at any byte inside the first page.
    return pages(n + PAGE-1) if n else 0


def geometry(logical=ROOT, limit=CAP):
    check(type(logical) is int and 0 < logical <= 8*1024*MIB and logical % 512 == 0, 'disk size')
    check(type(limit) is int and MIB <= limit <= 1024*MIB and limit % MIB == 0, 'cap')
    chunks = (logical + CHUNK-1)//CHUNK
    table = chunks*4
    wire = pages(64+table)*PAGE
    prefix = 192 + 2*wire
    offset = pages(prefix)*PAGE
    slots, tail = divmod(limit-offset, CHUNK)
    check(slots > 0, 'no complete slot')
    size = offset + slots*CHUNK
    return dict(chunks=chunks, index=48*chunks, map_in_memory=table, map_wire=wire,
                data_offset=offset, slots=slots, cow_file_bytes=size, cow_cap=limit,
                header_and_first_snapshot_pages=pages(192+wire)*PAGE,
                metadata_pages=offset//PAGE, data_pages=slots*CHUNK//PAGE,
                file_pages=size//PAGE, free_pages_in_empty_mount=tail//PAGE,
                snapshot_padding=wire-64-table, prefix_padding=offset-prefix,
                slot_payload_bytes=slots*CHUNK, one_sector_per_slot_bytes=slots*512,
                one_4k_write_per_slot_bytes=slots*PAGE)


def heap_and_stack(abi, g, reopen):
    a = abi['arm64']
    objects = dict(disk=a['disk'], index=g['index'], map=g['map_in_memory'],
                   wire=g['map_wire'], decoder=a['decoder_max'])
    # The slot bitmap only exists when validating an existing snapshot.
    # Two validations are sequential. No slot bitmap on fresh creation.
    persistent = sum(objects.values())
    if reopen:
        objects['seen'] = g['slots']
    stack = sum(abi['stack_frame_sums'].values()) + 2*a['adapter'] + a['info']
    worst = {k:span(v) for k,v in objects.items()}
    worst['stack'] = span(stack)
    counted = sum(worst.values())*PAGE
    return dict(heap_payload=objects, arm64_persistent_with_max_decoder=persistent,
                arm64_persistent_except_decoder=persistent-a['decoder_max'],
                modeled_stack_bytes=stack, separate_page_spans=worst,
                selected_page_span_bytes=counted, unused_of_backend_8mib_bytes=8*MIB-counted)


def report():
    src = sources()
    arm = probe()
    a = arm['arm64']
    const = dict(chunk=CHUNK, base_header=160, index_entry=48, cow_header=192, map_header=64,
                 map_entry=4, decoder_max=524288, compressed=66560, cache=CHUNK, scratch=CHUNK,
                 sector=512, segments=6144, visited=32)
    check(all(a[k] == v for k,v in const.items()), 'ARM64 layout')
    g = geometry()
    old = json.loads(src['comparison.json'])['disk']
    route = json.loads(src['audit.json'])
    check(all(g[k] == v for k,v in old.items() if k != 'base_page_bytes'), 'published geometry')
    check(g['cow_file_bytes'] == route['cow_archive_bytes'], 'historical length')
    check(g['cow_cap'] == route['s35_admission']['cow_full_cap_including_metadata_bytes'], 'cap')
    historical = src['P1-COMPRESSED-BLOCK-QUALIFICATION-20261218.md']
    check(all(s in historical for s in ('49,152 / 20,461','2,653,296','7,638,128','268,382,208',
        route['base_sha256'],route['compressed_base_recorded_sha256'],
        sha256(src['replay_compressed_disk.c'].encode()).hexdigest())), 'qualification')
    check(geometry(ROOT, 256*MIB)['cow_file_bytes'] == 268382208, 'old 256 MiB example')
    inferred = 2653296 - g['index'] - arm['host_disk_struct']
    big = geometry(8*1024*MIB, 2*MIB)
    check(0 < inferred <= a['decoder_max'] and
          sum(big[k] for k in ('index','map_in_memory','map_wire')) + inferred +
          arm['host_disk_struct'] == 7638128, '8 GiB cross-check')
    shell = src['launch_stock_compressed_s35.sh']
    check(all(s in shell for s in ('19:37783:1332632:1', '682305938', '180224 ro',
        'cow_cap_mib=128 -v backend_mib=8','32768 rw', 'size=128m,mode=0700,nodev,nosuid,noexec',
        'COW=$COW_MOUNT/root.cow')), 'RAM paths')
    check(pages(BASE)*PAGE == 1332632*512 == old['base_page_bytes'], 'base residency')
    return dict(scope='stock 3 GiB disk only, installed1280, no live sample or launch',
                pinned_sources=PINS, abi=arm, cow=g,
                base=dict(logical_bytes=ROOT, guest_pages=ROOT//PAGE, sectors=ROOT//512,
                    omitted_zero_chunks=20461, stored_chunks=g['chunks']-20461,
                    index_pages=pages(g['index']), compressed_bytes=BASE, resident_pages=pages(BASE),
                    stored_payload_bytes=BASE-160-g['index']),
                published_host_check=dict(inferred_decoder_bytes=inferred,
                    predicted_3gib_cow_heap=2653296+g['map_in_memory']+g['map_wire'],
                    reproduced_8gib_cow_heap=7638128),
                fresh=heap_and_stack(arm,g,False), validation_only=heap_and_stack(arm,g,True),
                physical_peak_proved=False, desktop_write_demand_known=False)


if __name__ == '__main__':
    print(json.dumps(report(), indent=2, sort_keys=True))
