"""Linux-only synthetic checks; run with python3 -m unittest test_sealed_snapshot."""
import errno
import fcntl
import os
import unittest
from unittest.mock import patch

from debian_grub_preflight import sealed_file


class SealedSnapshotTests(unittest.TestCase):
    def test_exact_bytes_and_all_seals(self):
        for data in (b"", b"\0\xff" * 4097):
            with self.subTest(size=len(data)), sealed_file("synthetic", data) as stream:
                fd = stream.fileno()
                self.assertEqual(stream.tell(), 0)
                self.assertEqual(stream.read(), data)
                self.assertEqual(fcntl.fcntl(fd, fcntl.F_GET_SEALS),
                                 fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                                 fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
                with self.assertRaises(OSError) as failure:
                    os.pwrite(fd, b"x", 0)
                self.assertEqual(failure.exception.errno, errno.EPERM)
                with self.assertRaises(OSError) as failure:
                    os.ftruncate(fd, len(data)+1)
                self.assertEqual(failure.exception.errno, errno.EPERM)
                self.assertEqual(os.pread(fd, len(data), 0), data)

    def test_wrapper_creation_failure_closes_raw_descriptor(self):
        for wrapper_closes in (False, True):
            with self.subTest(wrapper_closes=wrapper_closes):
                self.check_wrapper_failure(wrapper_closes)

    def check_wrapper_failure(self, wrapper_closes):
        seen = []
        error = RuntimeError("injected fdopen failure")

        def refuse(fd, mode):
            seen.append(fd)
            self.assertEqual(mode, "w+b")
            if wrapper_closes:
                os.close(fd)
            raise error

        with patch("debian_grub_preflight.os.fdopen", side_effect=refuse):
            with self.assertRaises(RuntimeError) as failure:
                sealed_file("synthetic", b"test")
        self.assertIs(failure.exception, error)
        self.assertEqual(len(seen), 1)
        try:
            with self.assertRaises(OSError) as failure:
                os.fstat(seen[0])
            self.assertEqual(failure.exception.errno, errno.EBADF)
        finally:
            # Avoid a descriptor leak even when testing the original code.
            try:
                os.close(seen[0])
            except OSError as failure:
                if failure.errno != errno.EBADF:
                    raise


if __name__ == "__main__":
    unittest.main()
