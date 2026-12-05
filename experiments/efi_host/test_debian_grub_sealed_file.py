"""Offline Linux host regression: python3 experiments/efi_host/test_debian_grub_sealed_file.py."""
import errno
import fcntl
import os
import unittest
from unittest.mock import patch

from debian_grub_preflight import sealed_file


@unittest.skipUnless(hasattr(os, "memfd_create"), "Linux memfd required")
class SealedFileTests(unittest.TestCase):
    def test_snapshot_is_rewound_and_kernel_sealed(self):
        payload = b"\x00signed snapshot\xff\x00"
        with sealed_file("synthetic-grub", payload) as stream:
            fd = stream.fileno()
            self.assertFalse(os.get_inheritable(fd))
            self.assertEqual(stream.tell(), 0)
            self.assertEqual(stream.read(), payload)
            seals = (fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                     fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
            self.assertEqual(fcntl.fcntl(fd, fcntl.F_GET_SEALS) & seals, seals)
            for operation in (
                lambda: os.pwrite(fd, b"X", 0),
                lambda: os.ftruncate(fd, len(payload) + 1),
                lambda: os.ftruncate(fd, len(payload) - 1),
                lambda: fcntl.fcntl(fd, fcntl.F_ADD_SEALS, fcntl.F_SEAL_SEAL),
            ):
                with self.assertRaises(OSError) as caught:
                    operation()
                self.assertEqual(caught.exception.errno, errno.EPERM)
            self.assertEqual(os.pread(fd, len(payload), 0), payload)
        with self.assertRaises(OSError) as caught:
            os.fstat(fd)
        self.assertEqual(caught.exception.errno, errno.EBADF)

    def test_failed_sealing_closes_real_descriptor(self):
        real_create = os.memfd_create
        descriptors = []

        def tracked_create(*args, **kwargs):
            fd = real_create(*args, **kwargs)
            descriptors.append(fd)
            return fd

        with patch("debian_grub_preflight.os.memfd_create", side_effect=tracked_create), \
                patch("debian_grub_preflight.fcntl.fcntl", side_effect=OSError(errno.EPERM, "synthetic seal failure")):
            with self.assertRaisesRegex(OSError, "synthetic seal failure"):
                sealed_file("synthetic-ca", b"fixture")
        self.assertEqual(len(descriptors), 1)
        with self.assertRaises(OSError) as caught:
            os.fstat(descriptors[0])
        self.assertEqual(caught.exception.errno, errno.EBADF)


if __name__ == "__main__":
    unittest.main()
