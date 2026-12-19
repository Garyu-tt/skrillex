#!/usr/bin/env python3
"""Bounded unit qualification in an isolated existing-toolchain WSL directory."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import resource
import subprocess
import time

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
parser = argparse.ArgumentParser()
parser.add_argument('phase', choices=['prepare', 'default', 'fixed', 'stock'])
args = parser.parse_args()
P0 = Path('/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0')
O = Path(__file__).resolve().parent
S = O / 'source'
D = P0 / 'p1-integrated-runtime-proshka-20261218-v3/source'
COMMIT = 'bc4f213e88749d747ef051ba411a1a6c81936b76'
TREE = 'f4958b4a73e73cff99f6fb5c45a2adc69b3eac65'
CC = '/usr/bin/aarch64-linux-gnu-gcc'
result = O / 'result.json'
report = json.loads(result.read_bytes()) if result.exists() else dict(
    schema='p1-cmpxchg8b-arm-units-v1', candidate=COMMIT, tree=TREE,
    commands=[], phases=[], complete=False, passed=False,
    full_runtime_build=False, physical_execution=False)
assert args.phase not in report['phases']


def sha(b):
    return hashlib.sha256(b).hexdigest()


def save():
    tmp = result.with_suffix('.tmp')
    tmp.write_text(json.dumps(report, indent=2) + '\n')
    tmp.replace(result)


def git(root, *argv):
    return subprocess.check_output(['git', '-C', str(root), *argv]).decode().strip()


def run(name, argv, timeout=90):
    assert not (O / (name + '.stdout')).exists()
    cmd = [str(x) for x in argv]
    start = time.monotonic()
    p = subprocess.run(cmd, cwd=S if S.exists() else O, capture_output=True, timeout=timeout)
    row = dict(name=name, argv=cmd, exit_code=p.returncode, seconds=time.monotonic() - start)
    for kind in ['stdout', 'stderr']:
        raw = getattr(p, kind)
        (O / (name + '.' + kind)).write_bytes(raw)
        row[kind + '_sha256'] = sha(raw)
    report['commands'].append(row)
    save()
    assert p.returncode == 0, (name, p.returncode, p.stderr[-2000:])
    return p


def verify_source():
    assert git(S, 'rev-parse', 'HEAD') == COMMIT
    assert git(S, 'rev-parse', 'HEAD^{tree}') == TREE
    assert not git(S, 'status', '--porcelain')


if args.phase == 'prepare':
    assert not S.exists()
    assert sha((O / 'source.bundle').read_bytes()) == 'f294c6dd68f10acd567990eb8fd8a9ffb1f6c66bb1e027451577437f6855b5af'
    report['donor_before'] = [git(D, 'rev-parse', 'HEAD'), git(D, 'status', '--porcelain')]
    assert report['donor_before'] == ['f393c2468a791dbaf3c8d740eebcc2539623e246', '']
    run('clone', ['git', 'clone', '--no-checkout', '--no-hardlinks', D, S])
    run('fetch', ['git', '-C', S, 'fetch', O / 'source.bundle', 'HEAD'])
    run('checkout', ['git', '-C', S, 'checkout', '--detach', COMMIT])
    verify_source()
    paths = git(S, 'ls-files', 'source', 'include', 'tests', 'Makefile').splitlines()
    seals = []
    for name in paths:
        raw = (S / name).read_bytes()
        blob = hashlib.sha1(b'blob ' + str(len(raw)).encode() + b'\0' + raw).hexdigest()
        assert blob == git(S, 'rev-parse', COMMIT + ':' + name)
        seals.append(dict(path=name, bytes=len(raw), sha256=sha(raw), git_blob=blob))
    report['tracked_input_seals'] = seals
    report['compiler_sha256'] = sha(Path(CC).read_bytes())
    assert report['compiler_sha256'] == '50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603'
    run('compiler', [CC, '--version'])
else:
    verify_source()
    common = ['make', '-j1', 'CROSS_CC=' + CC, 'CFLAGS=-O2 -mcpu=cortex-a57 -mno-outline-atomics']
    qemu = ['qemu-aarch64', '-cpu', 'cortex-a57']
    if args.phase == 'default':
        build = O / 'default'
        targets = ['x64-cmpxchg8b', 'x64-cpuid', 'x64-system-cpuid', 'exodus-cmpxchg']
        run('build-default', common + ['BUILD_DIR=' + str(build)] + [build / 'aarch64' / n for n in targets])
        for name in targets:
            run('default-' + name, qemu + [build / 'aarch64' / name], 30)
    elif args.phase == 'fixed':
        target = O / 'fixed-cx8'
        rule = O / 'fixed.mk'
        rule.write_text(str(target) + ': tests/x64_cmpxchg8b_regression.c $(SYSTEM_MATRIX) $(LD16_FIXED)\n'
            '\t$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) '
            '-static -pthread -Wl,--gc-sections -UNDEBUG $< tests/x64_native_fixed_cache_arena.c '
            '$(X64_NATIVE_BORROWED_TEST) source/native_code.c -o "$@"\n')
        run('build-fixed', common + ['-f', 'Makefile', '-f', rule, target])
        run('fixed-cx8', qemu + [target], 30)
    elif args.phase == 'stock':
        source = O / 'stock/x64_stock_isa_gate_regression.c'
        targets = [O / 'stock-default', O / 'stock-diagnostic']
        rule = O / 'stock.mk'
        text = ''
        for i, target in enumerate(targets):
            flags = ' $(LD16_DIAGNOSTIC_FLAGS)' if i else ''
            text += str(target) + ': ' + str(source) + ' $(SYSTEM_MATRIX)\n'
            text += '\t$(CROSS_CC) $(CPPFLAGS) -Itests $(CFLAGS) $(PEDANTIC)' + flags + \
                    ' -static -UNDEBUG $< $(X64_TEST) -o "$@"\n'
        rule.write_text(text)
        run('build-stock', common + ['-f', 'Makefile', '-f', rule, *targets])
        for name, target in zip(['stock-default', 'stock-diagnostic'], targets):
            actual = run(name, qemu + [target], 30)
            assert b'"isa_1":0' in actual.stdout and b'"rejected":true' in actual.stdout
    verify_source()
report['donor_after'] = [git(D, 'rev-parse', 'HEAD'), git(D, 'status', '--porcelain')]
assert report['donor_after'] == report['donor_before']
report['phases'].append(args.phase)
report['complete'] = report['passed'] = set(report['phases']) == {'prepare', 'default', 'fixed', 'stock'}
save()
print(json.dumps(dict(phase=args.phase, passed=True, all_complete=report['complete'],
                     command_count=len(report['commands']))))
