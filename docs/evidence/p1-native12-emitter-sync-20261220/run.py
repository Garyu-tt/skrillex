#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare stock dense retry and a single preflight on immutable local USIR."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import resource
import statistics
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
PINS = {
    'source/aarch64_emit.c': 'cbc2a4144418c70833f876d34bd10e8608e79a99215da23c00c8c35a02e81a27',
    'source/native_code.c': '36886fca486f88e96c417398407bf6320d472e475e28ed795fd0177f13e2a7ff',
    'source/usir.c': 'f88857f897c7597916a6f78d934d034156271776d91768b367cd0180131cf307',
    'source/x64_lift.c': '2a42aeb1f19f1251dc1e2ce900b58579c5e45b8426f0e9eec9943d80172327bd',
    'source/native_code_fixed_internal.h': '0e057905ecd04dde459297125376514e33e60c7ab068cd6d1871d18166e5330e',
    'include/skrillex/aarch64_emit.h': 'b384960dc4ccfca2a4c65e54b6c92360ab2f1df9b1e69008900a970f668d81ea',
    'include/skrillex/native_code.h': '93f4fe3122b4251b82bcc4e2580d06b2878da02f42943a5c51facad73cce13de',
    'include/skrillex/usir.h': '951836de1dc57ec33fd344d1aa1b53b228279ef897a61deca150d5d24b853ddd',
    'include/skrillex/x64_fixed_cache_stats.h': 'cba679d2fe996bd080aa48b634d01fdf67270268e10fa2d339c07582e9edb07a',
    'source/x64_native_fixed_cache.h': 'dcc1d84b26359768b4bc59e201bcfda12034499a2007b1bdf95acb10618d9e53',
    'source/x64_native_fixed_cache_dense.h': 'f4af67d6cd9e2ceb315183a2d045866b2c3fab64b47c955c49fc4d00c3d615db',
    'tests/x64_native_fixed_cache_config.h': '52dbc323d36c4a67a6e8fbefa304389ca05e5eae6b533c563a02db94a3794b18',
    'tests/x64_native_fixed_cache_arena.c': 'daacdf9f9e322f6462b3188a318a4e2f3e5647d0c4f0c1e5361ec4ac4e7469df',
    'tests/x64_native_fixed_cache_diagnostics.c': '0247430d5d18f487aca41fdb308461d90d9356974fdfcd908e2a412ea828f71a',
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare(repo, scratch):
    # Keep the original public emitter and build a second internal entry in
    # the same disposable translation unit. Both call preflight_machine().
    emitter = (repo / 'source/aarch64_emit.c').read_text()
    start = emitter.index('SkrAarch64EmitStatus skr_aarch64_emit_machine(')
    end = emitter.index('const char *skr_aarch64_emit_status_name(', start)
    candidate = emitter[start:end].replace('skr_aarch64_emit_machine(', 'probe_once(')
    candidate = candidate.replace('SkrAarch64EmitResult *result) {',
                                  'SkrAarch64EmitResult *result, uint8_t **selected, uint8_t *fallback, size_t limit) {')
    mark = '    if (!output) return SKR_AARCH64_EMIT_OK;'
    assert candidate.count(mark) == candidate.count('preflight_machine(program, result, &plan)') == 1
    candidate = candidate.replace(mark, '''    if (output && result->code_size > output_capacity && result->code_size <= limit) {
        *selected = output = fallback;
        output_capacity = limit;
    }
''' + mark)
    (scratch / 'emit.c').write_text(emitter + '\n' + candidate)
    # An external wrapper around the actual constant-size checks. No LTO.
    (scratch / 'guard.c').write_text('''#include "native_code.c"
SkrNativeCodeStatus probe_checks(const uint8_t *code, size_t size) {
    SkrNativeCodeResult result;
    reset_result(&result);
    SkrNativeCodeStatus rc = validate_code(code, size, &result);
    if (rc != SKR_NATIVE_CODE_OK) return rc;
    return bare_metal_span_valid(code, size) ? SKR_NATIVE_CODE_OK : SKR_NATIVE_CODE_PROTECTION_FAILED;
}
''')
    fixture = (repo / 'tests/x64_native_fixed_cache_diagnostics.c').read_text()
    body = fixture[fixture.index('static size_t exact_guest('):fixture.index('static void dense_emit_boundaries(')]
    (scratch / 'exact_guest.inc').write_text(body)


def compile_and_run(repo, scratch, arm):
    compiler = '/usr/bin/aarch64-linux-gnu-gcc' if arm else '/usr/bin/gcc'
    binary = scratch / ('probe-arm64' if arm else 'probe-amd64')
    flags = ['-std=c11', '-O2', '-D_GNU_SOURCE', '-Wall', '-Wextra', '-Werror', '-Wpedantic',
             '-UNDEBUG', '-I', scratch, '-I', repo / 'include', '-I', repo / 'source',
             '-include', repo / 'tests/x64_native_fixed_cache_config.h', '-DSKR_X64_FIXED_CACHE_2WAY=1',
             '-DSKR_X64_FIXED_CACHE_DENSE=1', '-DSKR_DIAGNOSTIC_FIXED_CACHE=1',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-Wl,--wrap=usir_validate']
    if arm:
        flags += ['-static', '-mcpu=cortex-a57', '-mno-outline-atomics',
                  '-Wl,--wrap=skr_x64_native_borrowed_test_sync', repo / 'tests/x64_native_fixed_cache_arena.c']
    cmd = [compiler, *flags, HERE / 'probe.c', scratch / 'emit.c', scratch / 'guard.c',
           repo / 'source/usir.c', repo / 'source/x64_lift.c', '-o', binary]
    subprocess.run(cmd, check=True, timeout=100, cwd=scratch)
    run = (['/usr/bin/qemu-aarch64', '-cpu', 'cortex-a57'] if arm else []) + [binary]
    result = subprocess.run(run, check=True, timeout=20, cwd=scratch, text=True, stdout=subprocess.PIPE)
    if arm:
        objdump = subprocess.check_output(['/usr/bin/aarch64-linux-gnu-objdump', '-d',
                                           '--disassemble=skr_native_code_execute_fixed_hit', binary], text=True)
        assert '\tisb' in objdump
        clear = subprocess.check_output(['/usr/bin/aarch64-linux-gnu-objdump', '-d',
                                         '--disassemble=__aarch64_sync_cache_range', binary], text=True)
        assert all(mnemonic in clear for mnemonic in ('cvau', 'ivau', 'dsb', 'isb'))
    return result.stdout.splitlines()


def main():
    if not __debug__:
        raise RuntimeError('Assertions required')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repository', type=Path)
    repo = parser.parse_args().repository.resolve(strict=True)
    assert os.uname().machine == 'x86_64'
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    os.nice(19)
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})
    os.environ.update(LC_ALL='C', TMPDIR=str(HERE), GIT_OPTIONAL_LOCKS='0', GIT_NO_LAZY_FETCH='1')
    assert all(sha(repo / name) == digest for name, digest in PINS.items())
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        scratch = Path(tmp)
        prepare(repo, scratch)
        host = compile_and_run(repo, scratch, False)
        arm = compile_and_run(repo, scratch, True)
        generated = sha(scratch / 'emit.c')
    assert all(sha(repo / name) == digest for name, digest in PINS.items())
    cases = [line for line in host if line.startswith('case ')]
    assert len(cases) == 6 and cases == arm[:6] and len(arm) == 7
    assert arm[-1] == 'qemu syncs=12 fresh=8 same_pe_hits=128 mismatched_pe=4 invalid_hits=4'
    out = []
    for line in cases:
        case, status, size, count, baseline, once = map(int, line.split()[1:])
        item = dict(kind=case, status=status, emitted_or_needed=size, usir_ops=count, validation_calls=[baseline, once])
        if status == 0:
            batch = [list(map(float, s.split()[2:])) for s in host if s.startswith(f'timing {case} ')]
            assert len(batch) == 8
            labels = ['stock_dense', 'single_plan', 'preflight_only', 'validate_usir_only', 'guard_only']
            item['amd64_thread_ns_median'] = {name: round(statistics.median(col), 2)
                                                for name, col in zip(labels, zip(*batch))}
            deltas = [100 * (t[0] - t[1]) / t[0] for t in batch]
            item['paired_reduction_pct_min_median_max'] = [round(f(deltas), 3) for f in (min, statistics.median, max)]
        out.append(item)
    print(json.dumps({'scope': 'AMD64 host emission only, QEMU AArch64 state and sync counts only',
                      'source_sha256': PINS, 'temporary_aggregate_emitter_sha256': generated,
                      'probe_sha256': sha(HERE / 'probe.c'), 'cases': out, 'qemu': arm[-1],
                      'fixed_hit_isb_present': True, 'arm_clear_cache_instructions_present': True,
                      'bytes_status_guards_and_usir_equivalent': True}, indent=2))


if __name__ == '__main__':
    main()
