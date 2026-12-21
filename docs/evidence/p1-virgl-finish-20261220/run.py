#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a local unmodified / patched-off / patched-on matrix with independent test clocks."""
import hashlib
import io
import json
import os
from pathlib import Path
import resource
import subprocess as sp
import sys
import tarfile
import tempfile

HERE = Path(__file__).resolve().parent
REVISION = 'c84b347c01184a3dbbba8d80ca5927938fd53df8'
FLAG = 'SKR_DIAGNOSTIC_VIRGL_FINISH'
TARGET = 'tools/linux/replay_gpu.c'
ADAPTER = 'tools/virgl/virtio_gpu_virgl.c'
UNITS = 'machine virtio_mmio virtio_block virtio_split x64_pic8259'.split()
HEADERS = UNITS + 'virtio_gpu x64_interrupt x64_lapic x64_mmu'.split()
FILES = [TARGET, ADAPTER, 'tools/linux/replay_gpu.h', 'tools/virgl/virtio_gpu_virgl.h',
         'tools/virgl/egl_device.h', 'source/virtio_gpu.c']
FILES += [f'source/{unit}.c' for unit in UNITS] + [f'include/skrillex/{h}.h' for h in HEADERS]
LOCAL = ['test.c', 'stubs/epoxy/egl.h', 'stubs/virglrenderer.h', 'stubs/virgl_hw.h']
EXPECTED = dict(success=13, timeouts=3, errors=5, overflow=0)
EXPECTED.update({'success-timed': 5, 'success-ns': 81111, 'timeout-timed': 1,
                 'timeout-ns': 5000002000, 'error-timed': 4, 'error-ns': 120,
                 'restore-skipped': 1})
BUILDS = [
    ('gcc', [], []),
    ('clang', ['-fsanitize=undefined', '-fno-sanitize-recover=all'], []),
    ('aarch64-linux-gnu-gcc', ['-mcpu=cortex-a57', '-mno-outline-atomics', '-static'],
     ['qemu-aarch64', '-cpu', 'cortex-a57']),
]
WARN = ['-std=c11', '-O2', '-Wpedantic', '-Wall', '-Wextra', '-Werror', '-UNDEBUG',
        '-Iinclude', '-Istubs']


def require(ok, why):
    if not ok:
        raise ValueError(why)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def run(w, *argv, reject=False):
    env = dict(PATH='/usr/bin:/bin', LC_ALL='C', TMPDIR=str(w), GIT_NO_LAZY_FETCH='1',
               GIT_ALLOW_PROTOCOL='file', GIT_OPTIONAL_LOCKS='0', GIT_CONFIG_NOSYSTEM='1',
               GIT_CONFIG_GLOBAL='/dev/null')
    p = sp.run(argv, env=env, cwd=w, timeout=60, capture_output=True)
    if reject:
        require(p.returncode and (FLAG+' must be 1').encode() in p.stderr, 'invalid flag accepted')
    elif p.returncode or p.stderr:
        sys.stderr.buffer.write(p.stderr)
        raise RuntimeError(f'{argv[0]} returned {p.returncode} or unexpected stderr')
    return p.stdout


def unpack(w, repository):
    archive = run(w, 'git', '-C', repository, 'archive', '--format=tar', REVISION, '--', *FILES)
    with tarfile.open(fileobj=io.BytesIO(archive), mode='r:') as src:
        require(src.pax_headers.get('comment') == REVISION, 'unexpected revision')
        require(sorted(m.name for m in src if m.isfile()) == sorted(FILES), 'source list mismatch')
        for name in FILES:
            (w / name).parent.mkdir(parents=True, exist_ok=True)
            (w / name).write_bytes(src.extractfile(name).read())
    for name in LOCAL:
        (w / name).parent.mkdir(parents=True, exist_ok=True)
        (w / name).write_bytes((HERE / name).read_bytes())
    original = (w / TARGET).read_bytes()
    run(w, 'patch', '--batch', '--forward', '--fuzz=0', '-p1', '-i', HERE / 'finish.patch')
    return original, (w / TARGET).read_bytes()


def verify(out, enabled):
    lines = out.decode('ascii').splitlines(keepends=True)
    close = [line for line in lines if line.startswith('gpu-virgl close-ok=')]
    require(len(close) == 3 and 'close-ok=0 ' in close[1] and 'close-ok=1 ' in close[2],
            'initialization failure, latched error or clean closure missing')
    require('fences=14 ' in close[1] and 'backend-failures=10 fence-waits=22 polls=0 ' in close[1],
            'wrong legacy counters')
    require(sum(line.startswith('case=') for line in lines) == 22, 'missing case')
    stats = [line for line in lines if line.startswith('gpu-finish-stats')]
    if enabled:
        require(len(stats) == 2, 'missing, repeated or spurious close record')
        for index, expected in enumerate((EXPECTED, {k: 0 for k in EXPECTED})):
            line = 'gpu-finish-stats version=1'
            for key in ('success', 'success-timed', 'success-ns', 'timeouts', 'timeout-timed',
                        'timeout-ns', 'errors', 'error-timed', 'error-ns', 'restore-skipped', 'overflow'):
                line += f' {key}={expected[key]}'
            require(stats[index] == line+'\n', 'finish counters differ: '+stats[index])
            pos = lines.index(stats[index])
            require(lines[pos-1] == close[index+1], 'misplaced close record')
    else:
        require(not stats, 'default produced diagnostic output')
    return ''.join(line for line in lines if line not in stats).encode('ascii')


def matrix(w, sources, build):
    cc, options, emulator = build
    common = [cc, *WARN, *options]
    original, modified = sources
    run(w, *common, '-c', *(f'source/{unit}.c' for unit in UNITS))
    run(w, *common, '-Dclock_gettime=native_clock', '-Dnanosleep=fake_sleep', '-c', ADAPTER)
    objects = [unit+'.o' for unit in UNITS] + ['virtio_gpu_virgl.o']
    reference = identical = measured = None
    profiles = {'pristine': [], 'off': [], 'on': ['-D'+FLAG+'=1'],
                'on-with-existing': ['-D'+FLAG+'=1', '-DSKR_DIAGNOSTIC_GPU_SUBMITS=1',
                                     '-DSKR_DIAGNOSTIC_GPU_BACKING=1']}
    for name, flags in profiles.items():
        (w / TARGET).write_bytes(original if name == 'pristine' else modified)
        if name != 'on-with-existing':
            # No sanitizer metadata or debug line numbers in the object equality test.
            run(w, cc, *WARN, *flags, '-c', TARGET, '-o', 'standalone.o')
            obj = (w / 'standalone.o').read_bytes()
            if name == 'pristine':
                identical = obj
            elif name == 'off':
                require(obj == identical, 'off object differs')
            else:
                require(obj != identical and b'gpu-finish-stats' in obj and
                        b'gpu-finish-stats' not in identical, 'instrumentation not isolated')
        run(w, *common, *flags, 'test.c', *objects, '-o', 'probe')
        out = run(w, *emulator, './probe')
        retained = verify(out, bool(flags))
        if not flags:
            require(reference is None or out == reference, 'default events differ')
            reference = out
        else:
            require(retained == reference, 'return values, events or old log changed')
            require(measured is None or measured == out, 'other diagnostics affected result')
            measured = out
    for value in (0, 2):
        run(w, cc, *WARN, f'-D{FLAG}={value}', '-fsyntax-only', TARGET, reject=True)
    return dict(cc=cc, options=options, emulator=emulator, same_off_object=True,
                reference_sha256=digest(reference), instrumented_sha256=digest(measured))


def main(repository):
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    os.nice(19-os.nice(0))
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        w = Path(tmp)
        sources = unpack(w, repository)
        builds = [matrix(w, sources, build) for build in BUILDS]
    for key in ['reference_sha256', 'instrumented_sha256']:
        require(len({b[key] for b in builds}) == 1, 'architectures disagree')
    return dict(revision=REVISION, target=TARGET, source_sha256=digest(sources[0]),
                patched_sha256=digest(sources[1]), patch_sha256=digest((HERE/'finish.patch').read_bytes()),
                builds=builds, cases_per_run=22, runs=4*len(builds), status='synthetic-only',
                extra_clock_reads_off=0, extra_clock_reads_on=42, counters=EXPECTED)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit('usage: run.py SKRILLEX_REPOSITORY')
    print(json.dumps(main(Path(sys.argv[1]).resolve(strict=True)), indent=2, sort_keys=True))
