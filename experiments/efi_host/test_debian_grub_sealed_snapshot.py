"""Linux-only synthetic checks: python3 experiments/efi_host/test_debian_grub_sealed_snapshot.py."""
import errno
import fcntl
import mmap
import os
import unittest

from debian_grub_preflight import sealed_file


class SealedSnapshotTests(unittest.TestCase):
    def test_immutable_bytes_and_size(self):
        for label, payload in (("debian-grub", b"MZ\x00\xff"), ("debian-ca", b"certificate\n")):
            with self.subTest(label=label), sealed_file(label, payload) as snapshot:
                fd = snapshot.fileno()
                self.assertEqual(snapshot.tell(), 0)
                self.assertEqual(snapshot.read(), payload)
                required = (fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                            fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
                self.assertEqual(fcntl.fcntl(fd, fcntl.F_GET_SEALS) & required, required)
                for attempt in (lambda: os.pwrite(fd, b"X", 0),
                                lambda: os.ftruncate(fd, len(payload) + 1),
                                lambda: os.ftruncate(fd, len(payload) - 1)):
                    with self.assertRaises(OSError) as error:
                        attempt()
                    self.assertEqual(error.exception.errno, errno.EPERM)
                with mmap.mmap(fd, 0, access=mmap.ACCESS_READ) as view:
                    self.assertEqual(view[:], payload)
                self.assertEqual(os.fstat(fd).st_size, len(payload))


if __name__ == "__main__":
    unittest.main()
