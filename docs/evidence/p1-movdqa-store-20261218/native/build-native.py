#!/usr/bin/env python3
"""Exact checkout, two AArch64 SIMD profiles; no physical Switch access."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import time

OUT = Path(__file__).resolve().parent
DONOR = OUT.parent / 'p1-integrated-runtime-20261218-v1/source'
SOURCE = OUT / 'source'
CC = Path('/usr/bin/aarch64-linux-gnu-gcc')
QEMU = Path('/usr/bin/qemu-aarch64')
COMMIT = 'f622be1e1c89537b8a08f1fcc94c8267614a3a28'
TREE = 'a9e34ad3a587793ce4225610f36fb2ee45f51f6b'
RESULT = {'schema': 'p1-movdqa-store-native-v1', 'started_unix': time.time(), 'commands': [],
          'source_commit': COMMIT, 'source_tree': TREE, 'physical_execution': False,
          'guest_modified': False, 'claim': 'Complete SIMD regression, including actual MOVDQA witness, under qemu-aarch64 Cortex-A57 on an exact clean source checkout.'}


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def state(path):
    def git(*args):
        return subprocess.check_output(['git', '-C', str(path), *args], text=True).strip()
    return {'head': git('rev-parse', 'HEAD'), 'tree': git('rev-parse', 'HEAD^{tree}'),
            'status': git('status', '--porcelain')}


def run(label, args, cwd=SOURCE, env=None, timeout=180):
    start = time.monotonic()
    argv = [str(x) for x in args]
    r = subprocess.run(argv, cwd=cwd, env=env, capture_output=True, timeout=timeout)
    stdout, stderr = OUT / (label + '.stdout'), OUT / (label + '.stderr')
    stdout.write_bytes(r.stdout)
    stderr.write_bytes(r.stderr)
    RESULT['commands'].append({'label': label, 'argv': argv, 'cwd': str(cwd),
            'exit_code': r.returncode, 'seconds': time.monotonic() - start,
            'stdout_sha256': sha(stdout), 'stderr_sha256': sha(stderr)})
    assert r.returncode == 0, (label, r.returncode, r.stderr.decode(errors='replace')[-2000:])
    return r.stdout


before = None
try:
    assert not (OUT / 'native-result.json').exists(), 'Preserve previous attempt'
    manifest = json.loads((OUT / 'input-manifest.json').read_text())
    assert sha(OUT / 'source.bundle') == manifest['source_bundle_sha256']
    before = state(DONOR)
    assert before == {'head': 'd664a40d456fafca979ea6f6ea6b8cac2b570455',
                      'tree': 'bd9747e03e92d9575ef713c29204a0d85b8939ad', 'status': ''}
    RESULT['donor_before'] = before
    run('clone', ['git', 'clone', '--no-local', '--no-checkout', DONOR, SOURCE], OUT)
    run('fetch', ['git', 'fetch', OUT / 'source.bundle', 'HEAD'])
    run('checkout', ['git', 'checkout', '--detach', COMMIT])
    assert state(SOURCE) == {'head': COMMIT, 'tree': TREE, 'status': ''}
    for name, digest in manifest['source_hashes'].items():
        assert sha(SOURCE / name) == digest, name
    assert sha(CC) == '50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603'
    RESULT['compiler'] = {'path': str(CC), 'sha256': sha(CC), 'identity': run('compiler-identity', [CC, '--version']).decode()}
    RESULT['qemu'] = {'path': str(QEMU), 'sha256': sha(QEMU), 'identity': run('qemu-identity', [QEMU, '--version']).decode()}
    RESULT['libc_a_sha256'] = sha('/usr/aarch64-linux-gnu/lib/libc.a')
    env = os.environ.copy()
    for name in ('CFLAGS', 'CPPFLAGS', 'LDFLAGS', 'CC', 'CROSS_CC', 'MAKEFLAGS', 'MFLAGS', 'LD_PRELOAD'):
        env.pop(name, None)
    targets = ['build/aarch64/x64-system-sse-move', 'build/aarch64/x64-system-sse-move-default']
    run('compile', ['make', '-j2', 'CROSS_CC=' + str(CC), *targets], env=env)
    RESULT['artifacts'] = []
    for target in targets:
        binary = SOURCE / target
        label = Path(target).name
        RESULT['artifacts'].append({'path': str(binary), 'bytes': binary.stat().st_size, 'sha256': sha(binary)})
        run(label + '-readelf', ['aarch64-linux-gnu-readelf', '-h', '-l', binary], env=env)
        out = run(label, [QEMU, '-cpu', 'cortex-a57', binary], env=env)
        if label == 'x64-system-sse-move':
            assert b'PASS (USIR)' in out and b'PASS (native AArch64)' in out, out
        else:
            assert b'Default profile: diagnostic SSE forms remain unavailable PASS' in out, out
    assert state(SOURCE) == {'head': COMMIT, 'tree': TREE, 'status': ''}
    RESULT['status'] = 'PASS'
except BaseException as exc:
    RESULT['status'] = 'FAIL'
    RESULT['error'] = repr(exc)
    raise
finally:
    if before is not None:
        RESULT['donor_unchanged'] = state(DONOR) == before
        if not RESULT['donor_unchanged']:
            RESULT['status'] = 'FAIL'
    RESULT['finished_unix'] = time.time()
    (OUT / 'native-result.json').write_text(json.dumps(RESULT, indent=2) + '\n')
    print(json.dumps(RESULT), flush=True)
