#!/usr/bin/env python3
"""Build only. No full guest, physical command or system installation."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import time

ROOT = Path('/workspace/scratch/a6a743c60dfe')
SOURCE = Path('/workspace/scratch/2c4a84bc3181/stock-baseline-honest-01/source')
OUT = SOURCE.parent
COMMIT = '0d04fe6fe3e4d69ab48af848053f99de344b12d1'

def git(*args):
    return subprocess.check_output(['git', '-C', str(SOURCE), *args]).decode().strip()

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

manifest = json.loads((OUT / 'source-manifest.json').read_text())
assert manifest['source_commit'] == COMMIT
for path, pin in manifest['files'].items(): assert sha(SOURCE / path) == pin['sha256'], path
assert not (OUT / 'build-result.json').exists()
command = [
    'make', '-j2', 'build/ld16-reference-software-capture', 'build/replay-software-output',
    'CC=/usr/bin/cc', 'CFLAGS=-O2',
    'LD16_DIAGNOSTIC_FLAGS=-DSKR_X64_SYSTEM_CANONICAL_PAIR -DSKR_DIAGNOSTIC_TRACK_OS_XMM',
    'VIRGL_CPPFLAGS=' + ' '.join('-I' + str(ROOT / p) for p in (
        'virgl-probe/native-deps/usr/include',
        'egl-probe-validation/include',
        'virgl-probe/virglrenderer-ca50e008863837e094747a69974dde3ae148aeaa-ca50e008863837e094747a69974dde3ae148aeaa/src',
        'virgl-probe/build-native/src')),
    'VIRGL_LDLIBS=' + str(ROOT / 'virgl-probe/build-native/src/libvirglrenderer.so.1') + ' -l:libepoxy.so.0',
    'SLIRP_CFLAGS=-I' + str(ROOT / 'skrillex-net-user-p1/build/net-user-deps/include/slirp'),
    'SLIRP_LIBS=' + str(ROOT / 'skrillex-net-user-p1/build/net-user-deps/lib/libslirp.so.0'),
    'ZSTD_CFLAGS=-I/usr/include', 'ZSTD_LIBS=-l:libzstd.so.1',
]
environment = dict(os.environ)
for name in ('LD_PRELOAD', 'LD_AUDIT'):
    environment.pop(name, None)
record = {'source_commit': COMMIT, 'source_tree': manifest['source_tree'],
          'argv': command, 'cwd': str(SOURCE), 'physical_operations': False,
          'whole_guest_started': False, 'source_changes': [],
          'partial_x87_advertisement': False,
          'profile_note': 'Keep the actual partial executor for development while leaving unqualified CPUID.FPU clear; do not bypass the stock ISA gate.',
          'start_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
          'compiler_version': subprocess.check_output(['/usr/bin/cc', '--version']).decode(),
          'compiler_sha256': sha(Path('/usr/bin/cc').resolve()),
          'recipe_sha256': sha(__file__)}
t = time.monotonic()
with (OUT / 'build.stdout').open('xb') as stdout, (OUT / 'build.stderr').open('xb') as stderr:
    result = subprocess.run(command, cwd=SOURCE, env=environment, stdout=stdout,
                            stderr=stderr, timeout=240)
record.update(exit_code=result.returncode, elapsed_seconds=time.monotonic() - t)
record['outputs'] = {n: {'bytes': (SOURCE / 'build' / n).stat().st_size,
                         'sha256': sha(SOURCE / 'build' / n)}
                     for n in ('ld16-reference-software-capture', 'replay-software-output')
                     if (SOURCE / 'build' / n).exists()}
record['logs'] = {n: {'bytes': (OUT / n).stat().st_size, 'sha256': sha(OUT / n)}
                  for n in ('build.stdout', 'build.stderr')}
record['source_clean_after'] = all(sha(SOURCE / path) == pin['sha256'] for path, pin in manifest['files'].items())
(OUT / 'build-result.json').write_text(json.dumps(record, indent=2) + '\n')
print(json.dumps(record))
assert result.returncode == 0
assert record['source_clean_after']
