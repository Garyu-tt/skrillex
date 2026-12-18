#!/usr/bin/env python3
"""Fresh, bounded host checks for the frozen x87 memory candidate."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

repo = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
phase = sys.argv[3] if len(sys.argv) > 3 else ''
assert phase in ('', '--resume-after-lsan', '--resume-default-parity')
resume = bool(phase)
out.mkdir(exist_ok=resume, parents=True)
records = json.loads((out / 'commands.json').read_text()) if resume else []
base = '0d04fe6fe3e4d69ab48af848053f99de344b12d1'
head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=repo, text=True).strip()
paths = subprocess.check_output(['git', 'diff', '--name-only', base, head, '--',
                                'Makefile', 'source', 'include', 'tests'], cwd=repo, text=True).splitlines()
paths += ['tests/x64_system_sse_move_regression.c', 'source/linux_direct_sha256.h',
          'include/skrillex/x87_fx64_image.h', 'source/x64_cpuid.c']
freeze = {p: hashlib.sha256((repo / p).read_bytes()).hexdigest() for p in paths}
source = {'head': head, 'tree': subprocess.check_output(['git', 'rev-parse', 'HEAD^{tree}'], cwd=repo, text=True).strip(),
          'base': base, 'files': freeze}
if resume:
    assert source == json.loads((out / 'source-freeze.json').read_text())
else:
    (out / 'source-freeze.json').write_text(json.dumps(source, indent=2) + '\n')

def run(name, argv, cwd=repo, env_override=None):
    start = time.monotonic()
    environment = os.environ.copy()
    if env_override: environment.update(env_override)
    p = subprocess.run(argv, cwd=cwd, capture_output=True, timeout=240, env=environment)
    for label, data in [('stdout', p.stdout), ('stderr', p.stderr)]:
        (out / (name + '.' + label)).write_bytes(data)
    records.append({'name': name, 'argv': argv, 'returncode': p.returncode,
                    'environment_override': env_override,
                    'seconds': time.monotonic() - start,
                    'stdout_sha256': hashlib.sha256(p.stdout).hexdigest(),
                    'stderr_sha256': hashlib.sha256(p.stderr).hexdigest()})
    (out / 'commands.json').write_text(json.dumps(records, indent=2) + '\n')
    print(name, p.returncode, flush=True)
    if p.returncode:
        raise RuntimeError(name + '\n' + p.stderr.decode(errors='replace')[-3000:])
    return p.stdout

if not resume:
    run('compiler', ['cc', '--version'])
    run('architecture', ['uname', '-m'])
profiles = [
    ('o2', '-O2', ['x64-x87-memory', 'x64-x87-memory-default', 'x64-x87-memory-native-oracle',
                   'x64-system-mmx-transfer', 'x64-system-sse-move', 'x64-fx-controls']),
    ('o0', '-O0 -g', ['x64-x87-memory', 'x64-x87-memory-default', 'x64-x87-memory-native-oracle']),
    ('asan-ubsan', '-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer', ['x64-x87-memory']),
]
for profile, flags, targets in ([] if resume else profiles):
    build = out / ('build-' + profile)
    run('build-' + profile, ['make', '-j2', 'BUILD_DIR=' + str(build), 'CFLAGS=' + flags] +
        [str(build / target) for target in targets])
    for target in targets:
        run(profile + '-' + target, [str(build / target)],
            env_override={'ASAN_OPTIONS': 'detect_leaks=0'} if profile == 'asan-ubsan' else None)
if phase == '--resume-after-lsan':
    assert records[-1]['name'] == 'asan-ubsan-x64-x87-memory' and records[-1]['returncode'] == 1
    error = (out / 'asan-ubsan-x64-x87-memory.stderr').read_text()
    assert 'LeakSanitizer does not work under ptrace' in error
    assert 'ERROR: AddressSanitizer' not in error and 'runtime error:' not in error
    run('asan-ubsan-x64-x87-memory-no-lsan', [str(out / 'build-asan-ubsan' / 'x64-x87-memory')],
        env_override={'ASAN_OPTIONS': 'detect_leaks=0'})
if phase != '--resume-default-parity':
    build = out / 'build-prior-x87'
    targets = ['x64-system-stack', 'x64-carry']
    run('build-prior-x87', ['make', '-j2', 'BUILD_DIR=' + str(build),
        'CPPFLAGS=-Iinclude -DSKR_DIAGNOSTIC_TRACK_OS_XMM'] + [str(build / t) for t in targets])
    for target in targets:
        run('prior-' + target, [str(build / target)])

parity = []
for filename in ['x64_run.c', 'x64_lift.c', 'x64_cpuid.c']:
    prior = out / 'baseline-source' / filename
    prior.parent.mkdir(exist_ok=True)
    prior.write_bytes(subprocess.check_output(['git', 'show', base + ':source/' + filename], cwd=repo))
    objects = []
    for name, file in [('baseline', prior), ('candidate', repo / 'source' / filename)]:
        dest = out / ('default-parity-' + name + '-' + filename + '.o')
        run('default-parity-object-' + name + '-' + filename,
            ['cc', '-Iinclude', '-Isource', '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror',
             '-c', str(file), '-o', str(dest)])
        objects.append(dest.read_bytes())
    assert objects[0] == objects[1], filename
    parity.append({'file': filename, 'bytes': len(objects[0]), 'sha256': hashlib.sha256(objects[0]).hexdigest()})
assert freeze == {p: hashlib.sha256((repo / p).read_bytes()).hexdigest() for p in freeze}
(out / 'result.json').write_text(json.dumps({'status': 'PASS', 'source': source, 'commands': len(records),
    'default_objects_identical': parity, 'physical_execution': False,
    'leak_check_boundary': 'LeakSanitizer cannot inspect threads under the host ptrace environment; ASan and UBSan run with detect_leaks=0',
    'completed_utc': datetime.datetime.now(datetime.timezone.utc).isoformat()}, indent=2) + '\n')
print('HOST X87 MEMORY QUALIFICATION PASS', len(records), flush=True)
