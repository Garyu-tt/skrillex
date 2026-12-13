"""Regression for inconsistent single-disk Profile 14 ZIP end records."""
import hashlib
import io
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

SCRIPT = Path(__file__).resolve().parents[1] / 'tools/linux/verify_profile14_artifact.py'
SOURCE = 'a' * 40

def digest(data):
    return hashlib.sha256(data).hexdigest()

def fixture(method, comment):
    image = bytes(2 * 1024 * 1024)
    members = {
        'linux-direct-elf4.bin': image,
        'linux-direct-elf4.elf': b'synthetic ELF',
        'linux-direct-elf4.map': b'synthetic map',
        'SHA256SUMS.linux-direct.txt': f'image-bytes {len(image)}\nimage-sha256 {digest(image)}\n'.encode(),
        'BUILD_INFO.txt': (f'source_commit={SOURCE}\nworkflow_run=123\nrun_attempt=1\n'
                           'compiler=fixture\nqualification=host-and-aarch64-diagnostics-only\n'
                           'pinned_kernel_replay=not-run-kernel-unavailable\n').encode(),
    }
    members['SHA256SUMS.artifact'] = ''.join(f'{digest(data)}  {name}\n' for name, data in members.items()).encode()
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, 'w', compression=method) as archive:
        archive.comment = comment
        for name, data in members.items():
            archive.writestr(name, data)
    return stream.getvalue()

class EndRecordTests(unittest.TestCase):
    def run_cli(self, data):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'artifact.zip'
            path.write_bytes(data)
            result = subprocess.run([sys.executable, *(['-O'] if sys.flags.optimize else []), str(SCRIPT), str(path),
                                     '--archive-sha', digest(data), '--source', SOURCE, '--run', '123', '--attempt', '1'],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(path.read_bytes(), data)
            return result

    def test_single_disk_end_record(self):
        for method in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
            for comment in (b'', b'normal ZIP comment'):
                data = fixture(method, comment)
                control = self.run_cli(data)
                self.assertEqual(control.returncode, 0, control.stderr)
                offset = len(data) - 22 - len(comment)
                self.assertEqual(data[offset:offset + 4], b'PK\x05\x06')
                for field, value in ((4, 1), (6, 1), (8, 5), (10, 7)):
                    with self.subTest(method=method, comment=comment, field=field):
                        damaged = bytearray(data)
                        struct.pack_into('<H', damaged, offset + field, value)
                        with zipfile.ZipFile(io.BytesIO(damaged)) as archive:
                            self.assertEqual(len(archive.infolist()), 6)
                            self.assertIsNone(archive.testzip())
                        result = self.run_cli(damaged)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('inconsistent ZIP end record', result.stderr)
                        self.assertNotIn('Traceback', result.stderr)

if __name__ == '__main__':
    unittest.main()
