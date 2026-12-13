"""Reject ZIP member names normalized by zipfile rather than matching the raw name."""
import hashlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / 'tools/linux/verify_profile14_artifact.py'
SOURCE = 'a' * 40


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture(alias=None):
    image = bytes(2 * 1024 * 1024)
    members = {
        'linux-direct-elf4.bin': image,
        'linux-direct-elf4.elf': b'ELF fixture',
        'linux-direct-elf4.map': b'map fixture',
        'SHA256SUMS.linux-direct.txt': f'image-bytes {len(image)}\nimage-sha256 {digest(image)}\n'.encode(),
        'BUILD_INFO.txt': (f'source_commit={SOURCE}\nworkflow_run=123\nrun_attempt=1\n'
                           'compiler=fixture\nqualification=host-and-aarch64-diagnostics-only\n'
                           'pinned_kernel_replay=not-run-kernel-unavailable\n').encode(),
    }
    members['SHA256SUMS.artifact'] = ''.join(f'{digest(data)}  {name}\n' for name, data in members.items()).encode()
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in members.items():
            archive.writestr(name + 'Xalias' if name == alias else name, data)
    raw = stream.getvalue()
    if alias is not None:
        old = (alias + 'Xalias').encode('ascii')
        assert raw.count(old) == 2
        raw = raw.replace(old, alias.encode('ascii') + b'\0alias')
    return raw, tuple(members)


class MemberNameTests(unittest.TestCase):
    def run_cli(self, raw):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'artifact.zip'
            path.write_bytes(raw)
            return subprocess.run([sys.executable, *(['-O'] if sys.flags.optimize else []), str(SCRIPT), str(path),
                                   '--archive-sha', digest(raw), '--source', SOURCE, '--run', '123',
                                   '--attempt', '1'], capture_output=True, text=True, timeout=30)

    def test_exact_names(self):
        raw, names = fixture()
        result = self.run_cli(raw)
        self.assertEqual(result.returncode, 0, result.stderr)
        for name in names:
            with self.subTest(name=name):
                malformed, _ = fixture(name)
                with zipfile.ZipFile(io.BytesIO(malformed)) as archive:
                    self.assertEqual(set(archive.namelist()), set(names))
                    self.assertEqual(archive.getinfo(name).orig_filename, name + '\0alias')
                result = self.run_cli(malformed)
                self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
                self.assertEqual(result.stdout, '')
                self.assertIn('Profile 14 artifact refused:', result.stderr)
                self.assertNotIn('Traceback', result.stderr)


if __name__ == '__main__':
    unittest.main()
