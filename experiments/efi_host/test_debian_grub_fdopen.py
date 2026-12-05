"""Offline Linux regression: python3 experiments/efi_host/test_debian_grub_fdopen.py."""
import errno
import fcntl
import os
import unittest
from unittest.mock import patch

from debian_grub_preflight import sealed_file


@unittest.skipUnless(hasattr(os, "memfd_create"), "Linux memfd required")
class DescriptorOwnershipTests(unittest.TestCase):
    def test_fdopen_failure_before_or_after_ownership(self):
        for already_closed in (False, True):
            with self.subTest(already_closed=already_closed):
                descriptors = []
                failure = OSError(errno.ENOMEM, "synthetic fdopen failure")

                def fail(fd, mode):
                    descriptors.append(fd)
                    if already_closed:
                        os.close(fd)
                    raise failure

                try:
                    with patch("debian_grub_preflight.os.fdopen", side_effect=fail):
                        with self.assertRaises(OSError) as caught:
                            sealed_file("synthetic", b"fixture")
                    self.assertIs(caught.exception, failure)
                    self.assertEqual(len(descriptors), 1)
                    with self.assertRaises(OSError) as closed:
                        os.fstat(descriptors[0])
                    self.assertEqual(closed.exception.errno, errno.EBADF)
                finally:
                    # Do not leak descriptors even on a failing baseline.
                    for fd in descriptors:
                        try:
                            os.close(fd)
                        except OSError as error:
                            if error.errno != errno.EBADF:
                                raise

    def test_normal_descriptor_is_owned_by_returned_stream(self):
        with sealed_file("synthetic", b"fixture") as stream:
            fd = stream.fileno()
            self.assertEqual(stream.read(), b"fixture")
            self.assertFalse(os.get_inheritable(fd))
            self.assertTrue(fcntl.fcntl(fd, fcntl.F_GET_SEALS) & fcntl.F_SEAL_WRITE)
        with self.assertRaises(OSError) as closed:
            os.fstat(fd)
        self.assertEqual(closed.exception.errno, errno.EBADF)


if __name__ == "__main__":
    unittest.main()
