import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

compile_argv = ['cc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-pedantic',
                str(HERE / 'backend.c'), '-o', str(HERE / 'backend')]
build = subprocess.run(compile_argv, capture_output=True, text=True)
assert build.returncode == 0, build.stderr
result = {'compile': {'argv': compile_argv, 'exit': build.returncode,
                      'stdout': build.stdout, 'stderr': build.stderr},
          'actual_runtime_header_sha256': digest(HERE / 'replay_disk_file.h'),
          'backend_sha256': digest(HERE / 'backend.c'), 'controls': []}
with tempfile.TemporaryDirectory(prefix='actual-replay-lock-') as name:
    path = Path(name) / 'disk.raw'
    path.write_bytes(bytes(range(256)) * 16)
    original = path.read_bytes()
    initial = digest(path)
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    st = os.fstat(fd)
    assert stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and st.st_size == len(original)
    identity = {key: getattr(st, key) for key in ('st_dev', 'st_ino', 'st_mode', 'st_nlink', 'st_size', 'st_mtime_ns', 'st_ctime_ns')}
    assert digest(path) == initial
    held = subprocess.run([str(HERE / 'backend'), str(path)], capture_output=True, text=True)
    observed = json.loads(held.stdout)
    assert held.returncode == 2 and observed == {'opened': False, 'errno': errno.EAGAIN}
    assert digest(path) == initial
    result['controls'].append({'name': 'supervisor-held-lock-reproduces-exit2', 'exit': held.returncode,
                               'stdout': held.stdout, 'stderr': held.stderr, 'digest_unchanged': True})
    assert all(getattr(os.lstat(path), key) == value for key, value in identity.items())
    # Proposed handoff: release immediately after the final identity check,
    # then let the actual runtime implementation acquire its own inode lock.
    os.close(fd)
    process = subprocess.Popen([str(HERE / 'backend'), str(path)], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    opened = json.loads(process.stdout.readline())
    assert opened == {'opened': True, 'size': len(original)}
    contender = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    try:
        fcntl.flock(contender, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError as exc:
        assert exc.errno in (errno.EAGAIN, errno.EWOULDBLOCK)
        blocked_errno = exc.errno
    else:
        raise AssertionError('runtime failed to retain its own exclusive lock')
    finally:
        os.close(contender)
    stdout, stderr = process.communicate('\n', timeout=10)
    assert process.returncode == 0 and not stdout and not stderr
    assert path.read_bytes() == original[:-1] + b'\x7d'
    result['controls'].append({'name': 'released-lock-runtime-open-lock-write-close',
                               'opened': opened, 'contender_errno': blocked_errno,
                               'exit': process.returncode, 'stdout': stdout, 'stderr': stderr,
                               'exact_write_verified': True})
    after = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    fcntl.flock(after, fcntl.LOCK_EX | fcntl.LOCK_NB)
    os.close(after)
    result['controls'].append({'name': 'runtime-close-releases-lock', 'passed': True})
result['status'] = 'PASS'
(HERE / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
print(json.dumps(result, indent=2))
