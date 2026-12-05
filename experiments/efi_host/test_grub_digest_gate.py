"""Package-free Linux regression for the digest gate after signature verification."""
import contextlib
import errno
import hashlib
import io
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import debian_grub_preflight as grub


class DigestGateTest(unittest.TestCase):
    def test_wrong_digest_never_dispatches_even_after_signature_success(self):
        data = b"synthetic image, not executable"
        der = b"synthetic anchor, not a certificate"
        digest = hashlib.sha256(data).hexdigest()
        with tempfile.TemporaryDirectory() as temp:
            image, ca = Path(temp) / "image", Path(temp) / "ca"
            image.write_bytes(data)
            ca.write_bytes(der)
            for mode in ("map_only", "next_service"):
                for matching in (False, True):
                    with self.subTest(mode=mode, matching=matching):
                        calls, descriptors = [], []

                        def run(command, *, pass_fds, check, timeout):
                            calls.append(command)
                            self.assertTrue(check)
                            self.assertEqual(timeout, 15)
                            if len(calls) == 1:
                                self.assertEqual(command[0], "sbverify")
                                cert_fd, image_fd = pass_fds
                                descriptors.extend(pass_fds)
                                self.assertEqual(os.pread(image_fd, len(data), 0), data)
                                self.assertGreater(os.fstat(cert_fd).st_size, 0)
                            else:
                                self.assertEqual(pass_fds, (descriptors[1],))
                                self.assertEqual(Path(command[0]).name,
                                                 "debian-grub-map" if mode == "map_only" else "debian-grub-entry")

                        output = io.StringIO()
                        with patch.object(grub, "FILE_SIZE", len(data)), \
                             patch.object(grub, "CA_SHA", hashlib.sha256(der).hexdigest()), \
                             patch.object(grub, "IMAGE_SHA", digest if matching else "0" * 64), \
                             patch.object(grub, "check_layout") as layout, \
                             patch.object(grub.subprocess, "run", side_effect=run), \
                             contextlib.redirect_stdout(output):
                            if matching:
                                grub.preflight(image, ca, **{mode: True})
                            else:
                                with self.assertRaisesRegex(ValueError, "unexpected Debian GRUB digest"):
                                    grub.preflight(image, ca, **{mode: True})
                            layout.assert_called_once()
                        self.assertEqual(len(calls), 2 if matching else 1)
                        self.assertEqual("Preflight passed" in output.getvalue(), matching)
                        self.assertEqual(len(descriptors), 2)
                        for fd in descriptors:
                            with self.assertRaises(OSError) as closed:
                                os.fstat(fd)
                            self.assertEqual(closed.exception.errno, errno.EBADF)
                        self.assertEqual(image.read_bytes(), data)
                        self.assertEqual(ca.read_bytes(), der)


if __name__ == "__main__":
    unittest.main()
