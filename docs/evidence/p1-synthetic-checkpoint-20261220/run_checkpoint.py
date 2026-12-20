#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a synthetic checkpoint witness. Images only travel through pipes."""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import subprocess as sp
import tempfile


HERE = Path(__file__).resolve().parent
SOURCES = """usir usir_opt aarch64_emit native_code block_cache x64_lift x64_run
x64_aot pe64_image elf64_image x64_interrupt x64_lapic x64_mmu machine
x64_syscall x64_cpuid x64_pic8259 x64_pit8254 x64_pci_config x64_uart16550
x64_rtc virtio_split""".split()
FLAGS = ['-D_GNU_SOURCE', '-DSKR_X64_SYSTEM_CANONICAL_PAIR', '-DSKR_DIAGNOSTIC_TRACK_OS_XMM',
         '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-Wpedantic']
RAM = 2*1024*1024
IMAGE = RAM+1236
DATA = 0x20000
CALLS = slice(56, 64)
TRANSCRIPT = slice(77, 81)
CONTINUOUS = '7591fae3c79a047bb7c9c5c996268b11cabf96486062adbd785905f780aad058'


def check(ok, issue):
    if not ok:
        raise ValueError(issue)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def command(argv, cwd, data=b''):
    p = sp.run(argv, cwd=cwd, input=data, capture_output=True, timeout=120)
    if p.returncode:
        raise RuntimeError(f'{Path(argv[0]).name} {argv[-1]} returned {p.returncode}\n'
                           +p.stderr[:2048].decode('utf-8', 'replace'))
    return p


def build(root, temp, sanitize, qemu):
    flags = FLAGS.copy()
    compiler = 'aarch64-linux-gnu-gcc' if qemu else 'cc'
    sources = [root/'source'/(name+'.c') for name in SOURCES] + [HERE/'checkpoint.c']
    if qemu:
        flags += ['-mcpu=cortex-a57', '-mno-outline-atomics', '-ffunction-sections',
                  '-fdata-sections', '-static', '-pthread', '-Wl,--gc-sections']
        sources.append(root/'tests/x64_native_fixed_cache_arena.c')
    if sanitize:
        flags += ['-fsanitize=undefined', '-fno-sanitize-recover=all']
    cc = [compiler, *flags, '-I'+str(root/'include'), '-I'+str(root/'source'),
          '-I'+str(root/'tools/linux')]
    if qemu:
        cc += ['-include', str(root/'tests/x64_native_fixed_cache_config.h')]
    objects = []
    deps = {}
    for src in sources:
        out = temp/(src.stem+'.o')
        command([*cc, '-MMD', '-c', src, '-o', out], temp)
        objects.append(out)
        dep = out.with_suffix('.d').read_text().replace('\\\n', ' ').split(':', 1)[1]
        for path in dep.replace('\\ ', '\0').split():
            path = Path(path.replace('\0', ' ')).resolve()
            if path != HERE/'checkpoint.c':
                deps[path.relative_to(root).as_posix()] = digest(path.read_bytes())
    binary = temp/'witness'
    command([*cc, *objects, '-o', binary], temp)
    source_seal = digest(''.join(f'{v}  {k}\n' for k, v in sorted(deps.items())).encode())
    return binary, {'compiler': command([compiler, '--version'], temp).stdout.decode().splitlines()[0],
                    'flags': flags, 'source_files': len(deps),
                    'source_set_sha256': source_seal,
                    'replay_system_sha256': deps['tools/linux/replay_system.c'],
                    'x64_run_sha256': deps['source/x64_run.c'],
                    'fixture_source_sha256': digest((HERE/'checkpoint.c').read_bytes())}


def verify(exe, qemu):
    wrapper = ['qemu-aarch64', '-cpu', 'cortex-a57', str(exe)] if qemu else [str(exe)]

    def run(mode, raw=b''):
        # Every invocation has a fresh address space, local device contexts,
        # machine map and CPU call. No shared temporary image or host cache.
        r = command([*wrapper, mode], exe.parent, raw)
        info, *extra = r.stderr.splitlines()
        meta = json.loads(info)
        if qemu:
            check(len(extra)==1 and extra[0].startswith(b'native replay total syncs='), 'sync report')
            meta['fresh_arena_syncs'] = int(extra[0].split(b'=')[1])
            check(meta['fresh_arena_syncs'] > 0, 'no fresh arena publication')
        else:
            check(not extra, 'unexpected extra diagnostics')
        check(len(r.stdout) == meta['bytes'] == IMAGE, 'wire size')
        check(digest(r.stdout) == meta['sha256'], 'independent wire digest')
        check(int.from_bytes(r.stdout[CALLS], 'little') == meta['calls'], 'calls field')
        check(meta['tsc'] == meta['retired'], 'synthetic deterministic TSC')
        check(r.stdout[76] == meta['tx_total'], 'transcript length')
        meta['ram_sha256'] = digest(r.stdout[-RAM:])
        meta['transcript_hex'] = r.stdout[77:77+r.stdout[76]].hex()
        return r.stdout, meta

    full, baseline = run('oracle')
    check(baseline['sha256'] == CONTINUOUS, 'unexpected stock oracle')
    check((baseline['retired'], baseline['calls'], baseline['phase'], baseline['rtc_phase'],
           baseline['pit_counter'], baseline['new_output'], baseline['xmm1'], baseline['esi'],
           baseline['halted'], baseline['result']) == (8209, 2, 1, 1026, 98, 3, 18, 18, 1, 2743),
          'stock execution results')
    check(full[TRANSCRIPT] == b'ABC\0' and
          full[-RAM+DATA:-RAM+DATA+8] == (18).to_bytes(4, 'little')+(2743).to_bytes(4, 'little'),
          'stock RAM or transcript')
    reports = []
    for label, cut, calls in [('first', 8192, 1), ('second', 8196, 2)]:
        expected, _ = run('oracle-'+label)
        pause, p = run('pause-'+label)
        check(pause == expected, 'full stock prefix mismatch')
        check((p['retired'], p['calls'], p['phase'], p['new_output'], p['rx_ready'], p['scratch'],
               p['halted'], p['shadow'], p['pit_write_phase'], p['pit_latch'], p['xmm1']) ==
              (cut, calls, cut % 8, 1, 1, 66, 0, calls-1, calls-1, (calls-1)*100, 18),
              'quiescent checkpoint state')
        check(pause[TRANSCRIPT] == b'A\0\0\0', 'prefix emission')
        restored, q = run('resume', pause)
        check(q['new_output'] == 2 and q['calls'] == calls+1, 'output replay or quota reset')
        diffs = [i for i, (a, b) in enumerate(zip(full, restored)) if a != b]
        check(diffs == ([] if cut == 8192 else [56]), 'unexpected differing state fields')
        check(restored[:56] == full[:56] and restored[64:] == full[64:], 'state mismatch')
        reports.append(dict(prefix_identical_to_stock=True, pause=p, resume=q,
                            full_image_equal=(restored == full), differing_offsets=diffs,
                            equal_except_call_counter=True, ram_equal=full[-RAM:] == restored[-RAM:]))
    # Only the two exact compiled-in synthetic image seals are admissible.
    refused = []
    for label, raw in [('truncated', pause[:-1]), ('trailing', pause+b'x'),
                       ('version', pause[:8]+b'\x02'+pause[9:]),
                       ('cpu', pause[:81]+bytes([pause[81]^1])+pause[82:]),
                       ('ram', pause[:-1]+bytes([pause[-1]^1]))]:
        p = sp.run([*wrapper, 'resume'], cwd=exe.parent, input=raw, capture_output=True, timeout=20)
        check(p.returncode == 2 and b'!strcmp(hash,' in p.stderr and not p.stdout, 'seal '+label)
        refused.append(label)
    negative = {}
    for field, key in [('phase', 'rtc_phase'), ('scratch', 'transcript_hex'),
                       ('ram-word', 'result'), ('xmm', 'esi'), ('pit-latch', 'pit_counter')]:
        bad, meta = run('resume-no-'+field, pause)
        check(bad[64:] != full[64:] and meta[key] != baseline[key], 'insensitive to '+field)
        negative[field] = {key: meta[key], 'expected': baseline[key]}
    ring = json.loads(command([*wrapper, 'ring-reset'], exe.parent).stdout)
    check(ring['cursor_before'] == ring['used_index_before'] == 3 and
          ring['cursor_after'] == ring['used_index_after'] == 0, 'virtqueue reset')
    return {'continuous': baseline, 'resumes': reports, 'rejected_images': refused,
            'omission_controls': negative, 'normal_virtio_split_init': ring}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=HERE.parents[2])
    parser.add_argument('--report', type=Path)
    engine = parser.add_mutually_exclusive_group()
    engine.add_argument('--ubsan', action='store_true')
    engine.add_argument('--qemu', action='store_true', help='Hosted AArch64 fixed-cache arena under qemu-aarch64')
    args = parser.parse_args()
    root = args.root.resolve(strict=True)
    check(platform.machine() == 'x86_64', 'run on Linux AMD64')
    with tempfile.TemporaryDirectory(prefix='skr-synthetic-') as name:
        tmp = Path(name)
        exe, evidence = build(root, tmp, args.ubsan, args.qemu)
        profile = 'AArch64 fixed sessions under QEMU' if args.qemu else 'AMD64 host with reference execution'
        report = {'schema': 'skr-synthetic-checkpoint-v1',
                  'profile': profile+', LD16, synthetic, no external time',
                  'source': evidence, 'runtime_commit': command(
                      ['git', '-C', root, 'rev-parse', 'HEAD'], tmp).stdout.decode().strip(),
                  'real_guest_or_device_used': False, 'native_session_tested': args.qemu,
                  'production_restore_supported': False, **verify(exe, args.qemu)}
    raw = json.dumps(report, indent=2)+'\n'
    if args.report:
        with args.report.open('xb') as f:
            f.write(raw.encode('ascii'))
    print(raw, end='')


if __name__ == '__main__':
    main()
