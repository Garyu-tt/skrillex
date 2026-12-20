#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One-core, offline Pixman replay. No kernel, disk, serial or physical runtime."""
import argparse
from pathlib import Path
import json
import os
import re
import resource
import subprocess
import tempfile
from pixman import digest, require, oracle, SHA, SIZE

HERE = Path(__file__).resolve().parent
SOURCE = '5cb0883777e67d136f34a49ddf9641c0df5a9669'
INPUTS = 'f131e8d7c56a4cef028f3d23178661f73a52814d736a3ef899a1caff8309ee1a'
STREAM = 'ebbb97d6bbf2aec43c4d3daea03a345777dd64a884841b09108d75beb3655486'
QEMU = Path('/usr/bin/qemu-aarch64')
CC = 'aarch64-linux-gnu-gcc'
CORE = ('usir block_cache x64_lift x64_run machine x64_mmu x64_lapic x64_interrupt '
        'x64_syscall x64_cpuid aarch64_emit native_code').split()
ARENA = 'x64_native_fixed_cache_arena.c'
CONFIG = 'x64_native_fixed_cache_config.h'
TESTS = [ARENA, CONFIG, 'x64_native_fixed_cache_prefix.c', 'x64_paged_regression.c']
COMMON = ['-O2', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wpedantic',
          '-D_GNU_SOURCE', '-UNDEBUG', '-ffunction-sections', '-fdata-sections',
          '-mcpu=cortex-a57', '-mno-outline-atomics', '-mgeneral-regs-only',
          '-mstrict-align', '-ffreestanding', '-fno-builtin',
          '-DSKR_DIAGNOSTIC_TRACK_OS_XMM', '-DSKR_DIAGNOSTIC_FIXED_CACHE=1',
          '-DSKR_X64_FIXED_CACHE_DENSE=1']
MODES = ('exact_first', 'exact_warm', 'small_first', 'small_warm')


def inputs(root):
    paths = [root/'source'/(name+'.c') for name in CORE] + [root/'tests'/name for name in TESTS]
    paths += list((root/'source').glob('*.h')) + list((root/'include/skrillex').glob('*.h'))
    lines = ''.join(digest(p.read_bytes())+'  '+p.relative_to(root).as_posix()+'\n'
                    for p in sorted(paths))
    require(digest(lines.encode()) == INPUTS, 'Skrillex sources differ')
    return len(paths)


def parse(out, err):
    rows = out.decode('ascii').splitlines()
    require(len(rows) == 4, 'four rows required')
    result = {}
    for idx, line in enumerate(rows):
        tokens = [x.split('=') for x in line.split()]
        r = {key: int(value) for key, value in tokens}
        require(len(r) == len(tokens) and min(r.values()) >= 0, 'malformed row')
        require((r.pop('split'), r.pop('pass')) == divmod(idx, 2), 'order')
        require(r['retired'] == 19567 and r['slices'] == (192 if idx < 2 else 1997), 'budget')
        require(r['lookups'] == r['blocks'] == r['hit_prefix'] + r['hit_full'] + r['misses']
                and r['reused'] == r['hit_prefix']+r['hit_full'], 'lookup partition')
        require(r['misses'] == sum(r['miss_'+x] for x in ('empty','pc','budget'))
                == r['emitter_calls'] == r['emit_success'], 'emission partition')
        require(r['full_fetches'] == r['nonsystem']+1040 and
                r['nonsystem'] == r['misses']+r['hit_full'], 'full fetch partition')
        require((r['push'],r['pop'],r['ret'],r['vectors']) == (384,384,192,80), 'system partition')
        result[MODES[idx]] = r
    syncs = re.fullmatch(rb'native replay total syncs=(\d+)\n', err)
    require(syncs and int(syncs[1]) == sum(row['emit_success'] for row in result.values()) + 90,
            'emissions plus calibration do not match sync total')
    return {'syncs_including_calibration': int(syncs[1]), 'measurements': result}


def check_matrix(profiles):
    for ways in (2, 4):
        base, look = [profiles[f'{ways}way_{kind}'] for kind in ('base','lookahead')]
        for mode in MODES:
            x, y = [profile['measurements'][mode] for profile in (base, look)]
            for key in ('retired','slices','blocks','reused','emitter_calls','miss_budget',
                        'miss_pc','miss_empty','fetch_ad_commits','fetch_ad_retries'):
                require(x[key] == y[key], f'lookahead changed {mode} {key}')
            require(y['hit_prefix']-x['hit_prefix'] == x['hit_full']-y['hit_full'] > 0,
                    'prefix conversion')
            require(y['executable_bytes'] < x['executable_bytes'], 'expected reduced requests')
    for kind in ('base','lookahead'):
        a, b = [profiles[f'{ways}way_{kind}']['measurements'] for ways in (2, 4)]
        require(a['exact_warm']['misses'] == b['exact_warm']['misses'] == 0,
                'exact reuse')
        require(a['small_warm']['misses'] > b['small_warm']['misses'] > 0,
                'short-budget effect')


def execute(root, lib, folder):
    env = {'PATH':'/usr/bin:/bin', 'LC_ALL':'C', 'TMPDIR':str(folder)}
    def invoke(cmd, data=b''):
        return subprocess.run(cmd, input=data, capture_output=True, check=True,
                              cwd=folder, env=env, timeout=100)
    count = inputs(root)
    stream, oracle_meta = oracle(lib)
    require(digest(stream) == STREAM, 'oracle stream')
    cc = [CC, *COMMON, *['-I'+str(root/d) for d in ('include','source','tests')],
          '-include', root/'tests'/CONFIG]
    core = [root/'source'/(name+'.c') for name in CORE if name != 'x64_run']
    core.append(root/'tests'/ARENA)
    invoke([*cc, '-c', *core])
    objects = [folder/(source.stem+'.o') for source in core]
    profiles = {}
    for ways in (2, 4):
        for look in (False, True):
            name = f'{ways}way_' + ('lookahead' if look else 'base')
            flags = [f'-DSKR_X64_FIXED_CACHE_{ways}WAY=1']
            if look:
                flags.append('-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1')
            binary = folder/'replay'
            invoke([*cc, *flags, '-static', '-pthread', '-Wl,--gc-sections',
                    '-Wl,--wrap=skr_machine_ram_span', '-Wl,--wrap=skr_x64_decode_system',
                    root/'source/x64_run.c', HERE/'probe.c', *objects, '-o', binary])
            run = invoke([QEMU, '-cpu', 'cortex-a57', binary], stream)
            profiles[name] = parse(run.stdout, run.stderr)
    require(inputs(root) == count, 'source change')
    check_matrix(profiles)
    return dict(schema='pixman-fixed-replay-v1', physical_execution=False,
                full_guest=False, source=SOURCE, source_files=count, sources_sha256=INPUTS,
                library_bytes=SIZE, library_sha256=SHA, native_amd64=oracle_meta,
                compiler=invoke([CC, '-dumpfullversion']).stdout.decode().strip(),
                qemu_sha256=digest(QEMU.read_bytes()), profiles=profiles,
                test_sha256={s:digest((HERE/s).read_bytes()) for s in ('run.py','pixman.py','probe.c')})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('library', type=Path)
    args = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    for which, size in [(resource.RLIMIT_AS, 1024**3), (resource.RLIMIT_FSIZE, 32*1024**2),
                        (resource.RLIMIT_CPU, 80)]:
        soft, hard = resource.getrlimit(which)
        cap = min([n for n in (size, soft, hard) if n != resource.RLIM_INFINITY])
        resource.setrlimit(which, (cap, cap))
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    os.nice(19)
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        print(json.dumps(execute(args.source.resolve(), args.library, Path(tmp)), indent=2))
