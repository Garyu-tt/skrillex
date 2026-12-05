"""Synthetic EFI probe layout checks, including when Python assertions are disabled."""
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import test_fragment


class ProbeLayoutTests(unittest.TestCase):
    def test_bounds(self):
        cases = (
            ('valid sector', 1024, 64, 512, 512, 'fragment_read.S', 512, None),
            ('valid two sectors', 1024, 64, 512, 512, 'subdir_read.S', 1024, None),
            ('short image', 1023, 64, 512, 512, 'fragment_read.S', 1, '1024-byte'),
            ('long image', 1025, 64, 512, 512, 'fragment_read.S', 1, '1024-byte'),
            ('late header', 1024, 240, 512, 512, 'fragment_read.S', 1, 'section header'),
            ('bad offset', 1024, 64, 512, 511, 'fragment_read.S', 1, '512-byte'),
            ('bad size', 1024, 64, 511, 512, 'fragment_read.S', 1, '512-byte'),
            ('oversized sector', 1024, 64, 512, 512, 'fragment_read.S', 513, 'exceeds'),
            ('oversized two sectors', 1024, 64, 512, 512, 'subdir_read.S', 1025, 'exceeds'),
        )
        for name, length, pe, size, offset, source, code_size, error in cases:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                control = Path(tmp) / 'control.efi'
                image = bytearray(length)
                struct.pack_into('<I', image, 60, pe)
                struct.pack_into('<II', image, pe + 280, size, offset)
                control.write_bytes(image)
                runners = []

                def run(args, **kwargs):
                    if args[0] == 'as':
                        return subprocess.CompletedProcess(args, 0)
                    if args[0] == 'objcopy':
                        Path(args[-1]).write_bytes(b'\x90' * code_size)
                        return subprocess.CompletedProcess(args, 0)
                    runners.append(args[0])
                    probe = Path(args[-1]).read_bytes()
                    self.assertEqual(probe[512:512 + code_size], b'\x90' * code_size)
                    self.assertEqual(len(probe), 512 + code_size)
                    status = 0 if args[0] == 'good' else 1
                    return subprocess.CompletedProcess(args, status, f'EFI return 0x{status:x},\n', '')

                with patch.object(test_fragment.subprocess, 'run', side_effect=run):
                    if error is None:
                        test_fragment.main('good', 'wrong', control, source)
                        self.assertEqual(runners, ['good', 'wrong'])
                    else:
                        with self.assertRaisesRegex(ValueError, error):
                            test_fragment.main('good', 'wrong', control, source)
                        self.assertEqual(runners, [])
                self.assertEqual(control.read_bytes(), image)


if __name__ == '__main__':
    unittest.main()
