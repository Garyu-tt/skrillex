"""Offline regression for the actual workflow's Debian archive identity guard.

Run on a Linux host with Bash and dpkg-deb; no network, root or guest needed.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

WORKFLOW = Path(__file__).resolve().parents[1] / '.github/workflows/linux-real-replay.yml'
PACKAGE = 'linux-image-6.8.0-1-generic'
VERSION = '6.8.0-1.1'


def guard():
    lines = [line.strip() for line in WORKFLOW.read_text(encoding='utf-8').splitlines()]
    start = lines.index('shopt -s nullglob')
    end = lines.index('mkdir extracted', start)
    return '\n'.join(lines[start:end])


@unittest.skipUnless(shutil.which('bash') and shutil.which('dpkg-deb'), 'Bash/dpkg-deb required')
class ArchiveGuard(unittest.TestCase):
    def test_real_archive_and_fail_closed_metadata(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            tree = root / 'package'
            (tree / 'DEBIAN').mkdir(parents=True)
            (tree / 'DEBIAN/control').write_text(
                f'Package: {PACKAGE}\nVersion: {VERSION}\nArchitecture: amd64\n'
                'Maintainer: Test <test@example.invalid>\nDescription: Synthetic fixture\n', encoding='utf-8')
            archive = root / 'valid.deb'
            subprocess.run(['dpkg-deb', '--build', str(tree), str(archive)],
                           check=True, capture_output=True, timeout=20)
            original = archive.read_bytes()
            wrapper = '''dpkg-deb() {
    command dpkg-deb "$@" || return "$?"
    if [[ "$3" == "$FAIL_FIELD" ]]; then return 9; fi
}
'''
            script = ('set -euo pipefail\n' + wrapper + guard() + '\nprintf "accepted\\n"\n')
            for case in ('valid', 'missing', 'ambiguous', 'symlink', 'wrong-package',
                         'wrong-version', 'Package', 'Version', 'Architecture'):
                with self.subTest(case=case):
                    work = root / case
                    work.mkdir()
                    if case == 'symlink':
                        (work / 'input.deb').symlink_to(archive)
                    elif case != 'missing':
                        shutil.copyfile(archive, work / 'input.deb')
                    if case == 'ambiguous':
                        shutil.copyfile(archive, work / 'extra.deb')
                    env = dict(os.environ, package=PACKAGE if case != 'wrong-package' else 'other',
                               version=VERSION if case != 'wrong-version' else '0.1', FAIL_FIELD=case)
                    result = subprocess.run(['bash', '-c', script], cwd=work, env=env,
                                            capture_output=True, text=True, timeout=10)
                    expected = 0 if case == 'valid' else 9 if case in ('Package','Version','Architecture') else 1
                    self.assertEqual(result.returncode, expected, result.stderr)
                    self.assertEqual(result.stdout, 'accepted\n' if case == 'valid' else '')
                    self.assertEqual(archive.read_bytes(), original)
                    if (work / 'input.deb').exists():
                        self.assertEqual((work / 'input.deb').read_bytes(), original)


if __name__ == '__main__':
    unittest.main()
