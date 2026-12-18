#!/usr/bin/env python3
import hashlib
import json
import pathlib
import subprocess
import sys
import time

r, baseline, q = map(pathlib.Path, sys.argv[1:])
q.mkdir(exist_ok=False)
records = []


def run(name, args):
    start = time.monotonic()
    result = subprocess.run(args, cwd=r, capture_output=True)
    for kind, data in [('stdout', result.stdout), ('stderr', result.stderr)]:
        (q / (name + '.' + kind)).write_bytes(data)
    records.append({'name': name, 'argv': args, 'exit_code': result.returncode,
                    'seconds': time.monotonic() - start,
                    'stdout_sha256': hashlib.sha256(result.stdout).hexdigest(),
                    'stderr_sha256': hashlib.sha256(result.stderr).hexdigest()})
    (q / 'commands.json').write_text(json.dumps(records, indent=2) + '\n')
    if result.returncode:
        raise RuntimeError(name + ': ' + result.stderr.decode()[-1500:])
    return result.stdout


cc = '/usr/bin/aarch64-linux-gnu-gcc'
emu = '/usr/bin/qemu-aarch64'
run('compiler-version', [cc, '--version'])
run('cxx-version', ['/usr/bin/aarch64-linux-gnu-g++', '--version'])
run('qemu-version', [emu, '--version'])
run('machine', ['uname', '-a'])
run('cpu', ['lscpu'])
native = q / 'build-native'
run('native-amd64', ['make', '-j2', 'BUILD_DIR=' + str(native),
                     'check-x64-sse-softfloat'])
build = q / 'build-arm'
armflags = '-O2 -mcpu=cortex-a57 -mno-outline-atomics'
run('arm-all-profiles', ['make', '-j2', 'BUILD_DIR=' + str(build),
                         'CFLAGS=' + armflags, 'CXXFLAGS=' + armflags,
                         'check-x64-sse-softfloat-aarch64'])
related = q / 'build-related'
run('arm-related-sse-build', ['make', '-j2', 'BUILD_DIR=' + str(related),
                             'CPPFLAGS=-Iinclude -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT',
                             'CFLAGS=' + armflags,
                             'LDFLAGS=' + str(build / 'aarch64/libskrillex-softfloat.a'),
                             str(related / 'aarch64/x64-system-sse-move')])
run('arm-related-sse-run', [emu, str(related / 'aarch64/x64-system-sse-move')])
run('arm-fixed-runtime-build', ['make', '-j2', 'BUILD_DIR=' + str(build),
                                'CFLAGS=' + armflags, 'CXXFLAGS=' + armflags,
                                str(build / 'aarch64/ld16-fixed-replay-softfloat')])
parity = []
for profile, defines in [('default', []),
                         ('previous-diagnostic', ['-DSKR_DIAGNOSTIC_TRACK_OS_XMM'])]:
    for file in ['x64_lift.c', 'x64_run.c']:
        outputs = []
        for name, source in [('baseline', baseline / 'source' / file),
                              ('candidate', r / 'source' / file)]:
            target = q / (profile + '-' + name + '-' + file + '.o')
            run(profile + '-object-' + name + '-' + file,
                [cc, '-Iinclude', '-Isource', '-O2', '-mcpu=cortex-a57',
                 '-mno-outline-atomics', '-std=c11', '-Wall', '-Wextra', '-Werror',
                 *defines, '-c', str(source), '-o', str(target)])
            outputs.append(target.read_bytes())
        if outputs[0] != outputs[1]:
            raise RuntimeError('object parity: ' + profile + '/' + file)
        parity.append({'profile': profile, 'file': file, 'bytes': len(outputs[0]),
                       'sha256': hashlib.sha256(outputs[0]).hexdigest()})

result = {'pass': True, 'commands': len(records), 'default_objects': parity,
          'physical_execution': False,
          'arm_execution': 'qemu-aarch64, reference and native execution modes'}
(q / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
print(json.dumps(result))
