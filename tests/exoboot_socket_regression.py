#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check stable nonregular launcher paths using real Unix-domain sockets."""
import os
import socket
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

PACKER = Path(__file__).resolve().parents[1] / 'tools/exoboot/pack_launcher.py'


@unittest.skipUnless(os.name == 'posix' and hasattr(socket, 'AF_UNIX'),
                     'requires POSIX Unix-domain sockets and symlinks')
class SocketPaths(unittest.TestCase):
    def test_input_and_output_sockets(self):
        with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as listener:
            root = Path(tmp)
            src, dst = root / 'raw.bin', root / 'packed.bin'
            endpoint, alias = root / 'sock', root / 'alias'
            raw = bytes(range(17))
            src.write_bytes(raw)
            dst.write_bytes(b'previous output')
            listener.bind(str(endpoint))
            listener.listen(1)
            listener.settimeout(3)
            alias.symlink_to(endpoint.name)
            inode = endpoint.stat()
            link_inode = alias.lstat()
            for path in (endpoint, alias):
                for source, output, reason in (
                    (path, dst, 'cannot read raw launcher: expected a regular input file'),
                    (src, path, 'cannot write packed launcher: expected a regular output file'),
                ):
                    with self.subTest(path=path.name, reason=reason):
                        result = subprocess.run([sys.executable, str(PACKER), str(source), str(output)],
                                                capture_output=True, text=True, timeout=5)
                        self.assertEqual(result.returncode, 2, result.stderr)
                        self.assertEqual(result.stdout, '')
                        self.assertIn(reason, result.stderr)
                        self.assertNotIn('Traceback', result.stderr)
                        now = endpoint.stat()
                        self.assertTrue(stat.S_ISSOCK(now.st_mode))
                        self.assertEqual((now.st_dev, now.st_ino), (inode.st_dev, inode.st_ino))
                        self.assertEqual(alias.lstat().st_ino, link_inode.st_ino)
                        self.assertEqual(os.readlink(alias), endpoint.name)
                        self.assertEqual(src.read_bytes(), raw)
                        self.assertEqual(dst.read_bytes(), b'previous output')
            with socket.socket(socket.AF_UNIX) as client:
                client.settimeout(3)
                client.connect(str(endpoint))
                with listener.accept()[0] as peer:
                    peer.settimeout(3)
                    client.sendall(b'x')
                    self.assertEqual(peer.recv(1), b'x')
            result = subprocess.run([sys.executable, str(PACKER), str(src), str(dst)],
                                    capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(dst.read_bytes(), raw + bytes(15) + b'SKRHAND1\x01\x00\x00\x00' + bytes(132))
            self.assertEqual(src.read_bytes(), raw)


if __name__ == '__main__':
    unittest.main()
