"""Package-free failure-path test; no signature validation or guest execution."""
import errno
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import debian_grub_preflight as preflight


class SnapshotCleanupTest(unittest.TestCase):
    def test_second_snapshot_failure_closes_first(self):
        data = b"synthetic image"
        der = b"synthetic CA"
        real_sealed = preflight.sealed_file
        for fail_second in (True, False):
            with self.subTest(fail_second=fail_second), tempfile.TemporaryDirectory() as root:
                image = Path(root) / "image"
                anchor = Path(root) / "ca"
                image.write_bytes(data)
                anchor.write_bytes(der)
                opened = []
                calls = []

                def seal(name, payload):
                    calls.append(name)
                    if name == "debian-ca" and fail_second:
                        raise OSError("injected second snapshot failure")
                    stream = real_sealed(name, payload)
                    opened.append((stream, stream.fileno()))
                    return stream

                with (patch.object(preflight, "CA_SHA", hashlib.sha256(der).hexdigest()),
                      patch.object(preflight, "FILE_SIZE", len(data)),
                      patch.object(preflight, "sealed_file", side_effect=seal),
                      patch.object(preflight, "check_layout", side_effect=ValueError("injected layout refusal")) as layout,
                      patch.object(subprocess, "run") as child):
                    expected = "injected second snapshot failure" if fail_second else "injected layout refusal"
                    with self.assertRaisesRegex(OSError if fail_second else ValueError, expected):
                        preflight.preflight(image, anchor, next_service=True)
                    child.assert_not_called()
                    self.assertEqual(layout.call_count, 0 if fail_second else 1)
                self.assertEqual(calls, ["debian-grub", "debian-ca"])
                self.assertEqual(len(opened), 1 if fail_second else 2)
                for stream, fd in opened:
                    self.assertTrue(stream.closed)
                    with self.assertRaises(OSError) as error:
                        os.fstat(fd)
                    self.assertEqual(error.exception.errno, errno.EBADF)
                self.assertEqual(image.read_bytes(), data)
                self.assertEqual(anchor.read_bytes(), der)


if __name__ == "__main__":
    unittest.main()
