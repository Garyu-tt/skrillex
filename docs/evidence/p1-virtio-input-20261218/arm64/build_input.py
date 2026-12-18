import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import time
import urllib.request

OUT = Path(__file__).resolve().parent
SOURCE_HASH = 'b4a5cfe2a01cf38f10b8c1959f6aba8a7de79e9069a6f10b1143e76ef2f8223d'
LIB_HASH = '0caf824971108f15bb2ad356433bae198d7d3bf1e82d43f63626e069e060bfa6'
LIB_URL = 'https://www.freedesktop.org/software/libevdev/libevdev-1.13.7.tar.xz'
RESULT = {'runs': [], 'claim': 'ARM64 user-mode QEMU regression; no physical input or guest driver',
          'start_unix': time.time(), 'libevdev_url': LIB_URL, 'libevdev_archive_sha256': LIB_HASH}


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def run(name, argv, cwd, env=None):
    before = time.monotonic()
    result = subprocess.run(argv, cwd=cwd, env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, timeout=180)
    stdout = OUT / (name + '.stdout')
    stderr = OUT / (name + '.stderr')
    stdout.write_bytes(result.stdout)
    stderr.write_bytes(result.stderr)
    RESULT['runs'].append({'name': name, 'argv': argv, 'cwd': str(cwd),
                          'exit_code': result.returncode, 'seconds': time.monotonic() - before,
                          'stdout_sha256': sha(stdout), 'stderr_sha256': sha(stderr)})
    assert result.returncode == 0, name + ' failed: ' + result.stderr[-1000:].decode(errors='replace')


def main():
    assert not (OUT / 'result.json').exists(), 'preserve an earlier completed attempt'
    assert sha(OUT / 'source.tar.gz') == SOURCE_HASH
    RESULT['source_archive_sha256'] = SOURCE_HASH
    archive = OUT / 'libevdev-1.13.7.tar.xz'
    if not archive.exists():
        with urllib.request.urlopen(LIB_URL, timeout=45) as response:
            data = response.read(2 * 1024 * 1024)
        assert hashlib.sha256(data).hexdigest() == LIB_HASH
        archive.write_bytes(data)
    assert sha(archive) == LIB_HASH
    cc = Path('/usr/bin/aarch64-linux-gnu-gcc')
    RESULT['compiler'] = {'path': str(cc), 'sha256': sha(cc),
                          'version': subprocess.check_output([str(cc), '--version'], text=True)}
    RESULT['qemu_version'] = subprocess.check_output(['qemu-aarch64', '--version'], text=True)
    RESULT['libc_a_sha256'] = sha('/usr/aarch64-linux-gnu/lib/libc.a')
    with tempfile.TemporaryDirectory(prefix='p1-input-a6a743-') as scratch:
        work = Path(scratch)
        source = work / 'source'
        source.mkdir()
        with tarfile.open(OUT / 'source.tar.gz') as tar:
            assert all(member.isfile() and not member.name.startswith('/') and
                       '..' not in Path(member.name).parts for member in tar.getmembers())
            tar.extractall(source)
        manifest = json.loads((source / 'source-manifest.json').read_text())
        assert manifest['source_commit'] == 'e77e619b726cfacfe9f79edc7f17f85a681db9e6'
        assert manifest['source_tree'] == '35a307cb3c8d70f884620f198708816b5f3de02e'
        for path, digest in manifest['files'].items():
            assert sha(source / path) == digest, path
        RESULT['source_manifest'] = manifest
        with tarfile.open(archive) as tar:
            assert all(not member.name.startswith('/') and '..' not in Path(member.name).parts
                       for member in tar.getmembers())
            tar.extractall(work)
        library = work / 'libevdev-1.13.7'
        env = os.environ.copy()
        env.update(CC=str(cc), CFLAGS='-O2', PKG_CONFIG_LIBDIR=str(work / 'empty-pkgconfig'))
        run('libevdev-configure', ['./configure', '--host=aarch64-linux-gnu',
                                  '--disable-shared', '--enable-static',
                                  '--disable-dependency-tracking'], library, env)
        run('libevdev-build', ['make', '-C', 'libevdev', '-j2'], library, env)
        static = library / 'libevdev/.libs/libevdev.a'
        RESULT['libevdev_static_sha256'] = sha(static)
        run('portable-build', ['make', 'build/aarch64/virtio-input'], source)
        run('adapter-build', ['make', 'BUILD_DIR=build/aarch64-input', 'build/aarch64-input/evdev-input',
                              'CC=' + str(cc), 'LDFLAGS=-static', 'LIBEVDEV_CFLAGS=-I' + str(library),
                              'LIBEVDEV_LIBS=' + str(static) + ' -lm'], source)
        RESULT['binaries'] = {}
        for name, relative in [('virtio-input', 'build/aarch64/virtio-input'),
                               ('evdev-input', 'build/aarch64-input/evdev-input')]:
            binary = source / relative
            shutil.copyfile(binary, OUT / name)
            RESULT['binaries'][name] = {'sha256': sha(binary), 'bytes': binary.stat().st_size}
            run(name + '-elf', ['aarch64-linux-gnu-readelf', '-h', '-l', str(binary)], source)
            run(name + '-test', ['qemu-aarch64', '-cpu', 'cortex-a57', str(binary)], source)
    RESULT['status'] = 'PASS'


try:
    main()
except BaseException as error:
    RESULT['status'] = 'FAIL'
    RESULT['error'] = repr(error)
    raise
finally:
    RESULT['finish_unix'] = time.time()
    (OUT / 'result.json').write_text(json.dumps(RESULT, indent=2) + '\n')
