"""Offline test of the real workflow's extracted kernel selection (no guest or network)."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

WORKFLOW = Path(__file__).resolve().parents[1] / '.github/workflows/linux-real-replay.yml'
PACKAGE = 'linux-image-6.8.0-1-generic'
IMAGE = 'vmlinuz-6.8.0-1-generic'
PAYLOAD = b'synthetic kernel\x00\xff'


def extraction_guard():
    lines = [line.strip() for line in WORKFLOW.read_text(encoding='utf-8').splitlines()]
    start = lines.index('mkdir extracted')
    end = lines.index('cp "$image" bzImage', start)
    return '\n'.join(lines[start:end + 1])


@unittest.skipUnless(shutil.which('bash') and shutil.which('dpkg-deb'), 'Bash/dpkg-deb required')
class KernelExtraction(unittest.TestCase):
    def test_exact_regular_image_in_fresh_real_boot_directory(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            external = root / 'external'
            external.mkdir()
            (external / IMAGE).write_bytes(b'unrelated external bytes')
            script = 'set -euo pipefail\nshopt -s nullglob\n' + extraction_guard()
            for case in ('valid', 'missing', 'wrong-name', 'ambiguous', 'file-link',
                         'directory-image', 'boot-link', 'stale-extraction'):
                with self.subTest(case=case):
                    work = root / case
                    work.mkdir()
                    tree = work / 'package'
                    (tree / 'DEBIAN').mkdir(parents=True)
                    (tree / 'DEBIAN/control').write_text(
                        f'Package: {PACKAGE}\nVersion: 1\nArchitecture: amd64\n'
                        'Maintainer: Test <test@example.invalid>\nDescription: Synthetic fixture\n',
                        encoding='utf-8')
                    boot = tree / 'boot'
                    if case == 'boot-link':
                        boot.symlink_to(external, target_is_directory=True)
                    else:
                        boot.mkdir()
                        if case == 'file-link':
                            (boot / IMAGE).symlink_to(external / IMAGE)
                        elif case == 'directory-image':
                            (boot / IMAGE).mkdir()
                        elif case == 'wrong-name':
                            (boot / 'vmlinuz-wrong').write_bytes(PAYLOAD)
                        elif case != 'missing':
                            (boot / IMAGE).write_bytes(PAYLOAD)
                            if case == 'ambiguous':
                                (boot / 'vmlinuz-other').write_bytes(PAYLOAD)
                    archive = work / 'input.deb'
                    subprocess.run(['dpkg-deb', '--build', str(tree), str(archive)],
                                   check=True, capture_output=True, timeout=20)
                    original = archive.read_bytes()
                    if case == 'stale-extraction':
                        (work / 'extracted/boot').mkdir(parents=True)
                        (work / 'extracted/boot' / IMAGE).write_bytes(b'old image')
                    result = subprocess.run(['bash', '-c', script], cwd=work,
                                            env=dict(os.environ, deb='./input.deb', package=PACKAGE),
                                            capture_output=True, text=True, timeout=10)
                    if case == 'valid':
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertEqual((work / 'bzImage').read_bytes(), PAYLOAD)
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stderr)
                        self.assertFalse((work / 'bzImage').exists())
                    self.assertEqual(archive.read_bytes(), original)
                    self.assertEqual((external / IMAGE).read_bytes(), b'unrelated external bytes')
                    if case == 'stale-extraction':
                        self.assertEqual((work / 'extracted/boot' / IMAGE).read_bytes(), b'old image')


if __name__ == '__main__':
    unittest.main()
