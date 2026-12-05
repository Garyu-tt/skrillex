"""Package-free Linux regression for the native GRUB snapshot helper."""
import errno
import fcntl
import os
import unittest
from unittest.mock import patch

from debian_grub_preflight import sealed_file


class SealedFileFailureTest(unittest.TestCase):
    def test_sealing_failure_closes_real_descriptor(self):
        captured = []
        failure = OSError(errno.EPERM, "injected F_ADD_SEALS failure")

        def refuse(stream, operation, mask):
            self.assertEqual(operation, fcntl.F_ADD_SEALS)
            captured.append(stream)
            self.assertEqual(os.fstat(stream.fileno()).st_size, 3)
            raise failure

        with patch("debian_grub_preflight.fcntl.fcntl", side_effect=refuse):
            with self.assertRaises(OSError) as raised:
                sealed_file("synthetic", b"abc")
        self.assertIs(raised.exception, failure)
        self.assertEqual(len(captured), 1)
        self.assertTrue(captured[0].closed)

    def test_success_is_rewound_and_immutable(self):
        mask = (fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
        with sealed_file("synthetic", b"abc") as stream:
            self.assertEqual(stream.tell(), 0)
            self.assertEqual(stream.read(), b"abc")
            self.assertEqual(fcntl.fcntl(stream, fcntl.F_GET_SEALS) & mask, mask)
            with self.assertRaises(OSError) as raised:
                os.pwrite(stream.fileno(), b"x", 0)
            self.assertEqual(raised.exception.errno, errno.EPERM)
            self.assertEqual(os.pread(stream.fileno(), 3, 0), b"abc")


if __name__ == "__main__":
    unittest.main()
