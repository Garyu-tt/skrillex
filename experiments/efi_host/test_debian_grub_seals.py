"""Fixture-free Linux regression for the signed GRUB immutable input snapshots."""
import errno
import fcntl
import mmap
import os
import unittest
from unittest.mock import patch

from debian_grub_preflight import sealed_file


class SnapshotSealTests(unittest.TestCase):
    def test_snapshot_is_readable_but_cannot_be_changed(self):
        for data in (b'', b'\x00fixture\xff', bytes(range(256)) * 32):
            with self.subTest(size=len(data)), sealed_file('synthetic', data) as stream:
                fd = stream.fileno()
                expected = (fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                            fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
                self.assertEqual(fcntl.fcntl(fd, fcntl.F_GET_SEALS) & expected, expected)
                self.assertFalse(os.get_inheritable(fd))
                self.assertEqual(stream.tell(), 0)
                self.assertEqual(stream.read(), data)
                mutations = [lambda: os.ftruncate(fd, len(data) + 1),
                             lambda: os.pwrite(fd, b'X', len(data))]
                if data:
                    mutations.extend((lambda: os.ftruncate(fd, len(data) - 1),
                                      lambda: os.pwrite(fd, b'X', 0),
                                      lambda: mmap.mmap(fd, len(data), access=mmap.ACCESS_WRITE)))
                for mutate in mutations:
                    with self.assertRaises(OSError) as refused:
                        mutate()
                    self.assertEqual(refused.exception.errno, errno.EPERM)
                stream.seek(0)
                self.assertEqual(stream.read(), data)
                self.assertEqual(os.fstat(fd).st_size, len(data))
            with self.assertRaises(OSError) as closed:
                os.fstat(fd)
            self.assertEqual(closed.exception.errno, errno.EBADF)

    def test_sealing_failure_closes_descriptor_before_retry(self):
        for exception in (OSError(errno.EIO, 'synthetic sealing failure'), KeyboardInterrupt()):
            with self.subTest(exception=type(exception).__name__):
                captured = []

                def fail(stream, operation, flags):
                    self.assertEqual(operation, fcntl.F_ADD_SEALS)
                    captured.append(stream.fileno())
                    raise exception

                with patch('debian_grub_preflight.fcntl.fcntl', side_effect=fail):
                    with self.assertRaises(type(exception)) as raised:
                        sealed_file('synthetic-failure', b'fixture')
                    self.assertIs(raised.exception, exception)
                self.assertEqual(len(captured), 1)
                with self.assertRaises(OSError) as closed:
                    os.fstat(captured[0])
                self.assertEqual(closed.exception.errno, errno.EBADF)
                with sealed_file('synthetic-retry', b'fixture') as stream:
                    self.assertEqual(stream.read(), b'fixture')


if __name__ == '__main__':
    unittest.main()
