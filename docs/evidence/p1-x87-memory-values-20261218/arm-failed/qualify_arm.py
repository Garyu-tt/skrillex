import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import sys
import time

repo, baseline, out = map(Path, sys.argv[1:4])
out.mkdir(exist_ok=False)
records = []
cc = '/usr/bin/aarch64-linux-gnu-gcc'
qemu = '/usr/bin/qemu-aarch64'

def run(name, argv):
    start = time.monotonic()
    p = subprocess.run(argv, cwd=repo, capture_output=True, timeout=240)
    for label, data in [('stdout', p.stdout), ('stderr', p.stderr)]:
        (out / (name + '.' + label)).write_bytes(data)
    records.append({'name': name, 'argv': argv, 'returncode': p.returncode,
        'seconds': time.monotonic() - start, 'stdout_sha256': hashlib.sha256(p.stdout).hexdigest(),
        'stderr_sha256': hashlib.sha256(p.stderr).hexdigest()})
    (out / 'commands.json').write_text(json.dumps(records, indent=2) + '\n')
    if p.returncode: raise RuntimeError(name + '\n' + p.stderr.decode(errors='replace')[-3000:])

def command(target, arm=True):
    dest = out / 'dry' / ('aarch64' if arm else '') / target
    argv = ['make', '-n', 'BUILD_DIR=' + str(out / 'dry'), 'CROSS_CC=' + cc,
            'CFLAGS=-O2' + (' -mcpu=cortex-a57 -mno-outline-atomics' if arm else ''), str(dest)]
    lines = subprocess.check_output(argv, cwd=repo, text=True).splitlines()
    return shlex.split(lines[-1])

run('compiler-version', [cc, '--version'])
run('qemu-version', [qemu, '--version'])
for target in ['x64-x87-memory', 'x64-x87-memory-native-oracle']:
    argv = command(target, False)
    argv[-1] = str(out / ('native-' + target))
    run('compile-native-' + target, argv)
    run('run-native-' + target, [argv[-1]])
for target in ['x64-x87-memory', 'x64-x87-memory-default', 'x64-system-mmx-transfer',
               'x64-system-sse-move', 'x64-fx-controls']:
    argv = command(target)
    argv[-1] = str(out / target)
    run('compile-' + target, argv)
    run('run-' + target, [qemu, argv[-1]])
parity = []
for filename in ['x64_run.c', 'x64_lift.c', 'x64_cpuid.c']:
    objects = []
    for name, tree in [('baseline', baseline), ('candidate', repo)]:
        dest = out / (name + '-' + filename + '.o')
        run('object-' + name + '-' + filename,
            [cc, '-Iinclude', '-Isource', '-O2', '-mcpu=cortex-a57', '-mno-outline-atomics',
             '-std=c11', '-Wall', '-Wextra', '-Werror', '-c', str(tree / 'source' / filename), '-o', str(dest)])
        objects.append(dest.read_bytes())
    assert objects[0] == objects[1], filename
    parity.append({'file': filename, 'bytes': len(objects[0]), 'sha256': hashlib.sha256(objects[0]).hexdigest()})
(out / 'result.json').write_text(json.dumps({'status': 'PASS', 'commands': len(records),
    'default_objects_identical': parity, 'physical_execution': False}, indent=2) + '\n')
print('ARM X87 MEMORY QUALIFICATION PASS', len(records))
