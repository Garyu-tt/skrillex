#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Hosted 2-way AArch64 core tests only, with the Native14 feature macros."""
from pathlib import Path
import hashlib
import os
import resource
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
CORE = ('usir block_cache x64_lift x64_run machine x64_mmu x64_lapic x64_interrupt '
        'x64_syscall x64_cpuid aarch64_emit native_code').split()
CPU = ['-DSKR_DIAGNOSTIC_' + f for f in ('TRACK_OS_XMM', 'X87_SOFTFLOAT', 'SSE_SOFTFLOAT',
                                        'SSE_UNMASKED', 'PROBE_AMD64_V1')]
CACHE = ['-DSKR_X64_FIXED_CACHE_2WAY=1', '-DSKR_X64_FIXED_CACHE_DENSE=1',
         '-DSKR_DIAGNOSTIC_FIXED_CACHE=1', '-DSKR_X64_SYSTEM_CANONICAL_PAIR']
ADAPTER = ['-DSKR_REPLAY_INSTALLED1280=1'] + ['-DSKR_REPLAY_'+f for f in
           ('NET_USER', 'GPU_VIRGL', 'INPUT_EVDEV', 'KERNEL_ZSTD', 'HOST_OUTPUT')]
OPTION = '-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1'
CC = ['aarch64-linux-gnu-gcc', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wpedantic',
      '-mcpu=cortex-a57', '-mno-outline-atomics', '-ffunction-sections', '-fdata-sections',
      '-D_GNU_SOURCE', '-UNDEBUG', '-Iinclude', '-Isource', '-Itests', '-Itools/linux',
      '-include', 'tests/x64_native_fixed_cache_config.h']
PINNED = {
    'source/x64_run.c':'e1270b78455c0f5c6b402fc6fc6be221bf76fec6d0c57a6394dfc8a2de165223',
    'source/x64_native_fixed_cache.h':'9f071727f32d10eecc0e0ea22f0a54a6bc8587198349b39f3c51add7fe69c157',
    'tests/x64_native_fixed_cache_prefix.c':'fd7a9fadf96defbf472f9cbb6e5173392a54d80948a9d37925e7bb837916d92c',
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def matrix(src, out):
    env = {'PATH':'/usr/bin:/bin', 'LC_ALL':'C', 'TMPDIR':str(out)}
    def run(args, timeout=60, **kw):
        return subprocess.run(args,cwd=src,env=env,check=True,timeout=timeout,**kw)
    for name, value in PINNED.items():
        require(sha(src/name) == value, 'different source '+name)
    cc = [*CC,*CPU,*CACHE,*ADAPTER]
    for args, guard in (([OPTION], b'memory lookahead requires'),
                        (CACHE+['-DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=0'], b'memory lookahead requires'),
                        (CACHE+[OPTION, '-DSKR_X64_FIXED_CACHE_4WAY=1'], b'four-way comparison requires')):
        bad = subprocess.run([*CC,*CPU,*args,'-fsyntax-only','source/x64_run.c'],cwd=src,env=env,
                             capture_output=True,timeout=20)
        require(bad.returncode and guard in bad.stderr,'negative option gate')
    for extra in ([], [OPTION]):
        run([*cc,*extra,'-fsyntax-only','tools/linux/replay_installed1280.c','tools/linux/replay.c','tools/linux/replay_system.c'])
    print('Hosted installed1280 syntax and three negative cache gates PASS', flush=True)
    libs = [out/'aarch64'/name for name in ('libskrillex-x87-softfloat.a','libskrillex-softfloat.a')]
    run(['make','-s','-j1','-f','tools/build/x86_softfloat.mk','-f','tools/build/x87_softfloat.mk',
         'CXXFLAGS=-O2','BUILD_DIR='+str(out),*libs],timeout=150)
    for lib in libs:
        print(lib.name,sha(lib),flush=True)
    # Only the runner and fixture import the cache header among these sources.
    sources = [Path('source')/(s+'.c') for s in CORE if s != 'x64_run']
    sources.append(Path('tests/x64_native_fixed_cache_arena.c'))
    objects = []
    for path in sources:
        obj = out/(path.stem+'.o')
        run([*cc,'-c',path,'-o',obj])
        objects.append(obj)
    for enabled in (False,True):
        extra = [OPTION] if enabled else []
        exe = out/'probe'
        run([*cc,*extra,HERE/'remap.c','source/x64_run.c',*objects,*libs,'-static','-pthread',
             '-Wl,--gc-sections','-Wl,--wrap=skr_machine_ram_span','-o',exe])
        print('memory_lookahead='+str(int(enabled)),flush=True)
        run(['qemu-aarch64','-cpu','cortex-a57',exe],timeout=20)


if __name__ == '__main__':
    os.sched_setaffinity(0,{min(os.sched_getaffinity(0))})
    os.nice(19)
    for kind, cap in ((resource.RLIMIT_CORE,0),(resource.RLIMIT_AS,768*1024**2),
                      (resource.RLIMIT_FSIZE,32*1024**2),(resource.RLIMIT_CPU,60)):
        value = min(n for n in (cap,*resource.getrlimit(kind)) if n != resource.RLIM_INFINITY)
        resource.setrlimit(kind,(value,value))
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        matrix(Path(sys.argv[1]).resolve(strict=True),Path(tmp))
