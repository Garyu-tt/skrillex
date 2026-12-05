"""Offline host input regression: no signed fixture or guest execution."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import debian_grub_preflight as target


class RegularInputs(unittest.TestCase):
    def test_fifo_refusal_without_writer(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fifo = root / "no-writer"
            os.mkfifo(fifo)
            link = root / "fifo-link"
            link.symlink_to(fifo)
            ca = root / "synthetic-ca"
            ca.write_bytes(b"test anchor")
            # A child timeout is a failure, not a successful refusal. Substitute
            # the CA hash only to reach the image input gate, never verification.
            script = '''
from pathlib import Path
import sys
from unittest.mock import patch
import debian_grub_preflight as target
image, ca = map(Path, sys.argv[1:3])
with patch.object(target, "CA_SHA", sys.argv[3]), \\
     patch.object(target, "sealed_file", side_effect=AssertionError("snapshot reached")), \\
     patch.object(target.subprocess, "run", side_effect=AssertionError("child reached")):
    try:
        target.preflight(image, ca, next_service=True)
    except ValueError as exc:
        if str(exc) != "expected regular input file":
            raise
    else:
        raise AssertionError("nonregular input accepted")
'''
            digest = hashlib.sha256(ca.read_bytes()).hexdigest()
            for bad in (fifo, link):
                for image, anchor in ((root / "missing", bad), (bad, ca)):
                    with self.subTest(image=image.name, anchor=anchor.name):
                        result = subprocess.run(
                            [sys.executable, "-c", script, str(image), str(anchor), digest],
                            cwd=Path(target.__file__).resolve().parent,
                            capture_output=True, text=True, timeout=5)
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertEqual(result.stderr, "")

    def test_regular_and_symlink_reads_remain_bounded(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "regular"
            path.write_bytes(b"abcdef")
            link = root / "link"
            link.symlink_to(path)
            for item in (path, link):
                with self.subTest(path=item.name):
                    self.assertEqual(target.read_regular(item, 3), b"abc")
                    self.assertEqual(target.read_regular(item, 8), b"abcdef")
            with self.assertRaises(OSError):
                target.read_regular(root, 1)
            with self.assertRaises(OSError):
                target.read_regular(root / "missing", 1)

    def test_ca_digest_refusal_precedes_image_read(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            ca = root / "wrong-ca"
            ca.write_bytes(b"not the pinned CA")
            with patch.object(target, "sealed_file") as seal:
                with self.assertRaisesRegex(ValueError, "^unexpected Debian CA$"):
                    target.preflight(root / "missing", ca)
                seal.assert_not_called()


if __name__ == "__main__":
    unittest.main()
