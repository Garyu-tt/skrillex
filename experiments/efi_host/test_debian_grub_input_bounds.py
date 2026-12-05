"""Offline input-boundary regression; no signed packages or guest execution."""
import hashlib
import io
import unittest
from contextlib import redirect_stdout
from unittest.mock import Mock, patch

import debian_grub_preflight as target


class TracedInput(io.BytesIO):
    def __init__(self, data):
        super().__init__(data)
        self.requests = []

    def read(self, size=-1):
        self.requests.append(size)
        return super().read(size)


def input_path(data):
    stream = TracedInput(data)
    path = Mock()
    path.open.return_value = stream
    return path, stream


class ReachedSnapshot(Exception):
    pass


class InputBounds(unittest.TestCase):
    # A synthetic CA hash is substituted only within these tests. This exercises
    # size/refusal ordering, not certificate validity or signature verification.
    ca = b"c" * 8192

    def exercise(self, ca_bytes, image_size, expected, reaches_image, reaches_snapshot=False):
        anchor, ca_stream = input_path(ca_bytes)
        image, image_stream = input_path(b"i" * image_size)
        output = io.StringIO()
        with (patch.object(target, "CA_SHA", hashlib.sha256(self.ca).hexdigest()),
              patch.object(target, "sealed_file", side_effect=ReachedSnapshot) as seal,
              patch.object(target, "check_layout") as layout,
              patch.object(target.subprocess, "run") as run,
              redirect_stdout(output)):
            if reaches_snapshot:
                with self.assertRaises(ReachedSnapshot):
                    target.preflight(image, anchor, next_service=True)
                seal.assert_called_once_with("debian-grub", b"i" * target.FILE_SIZE)
            else:
                with self.assertRaisesRegex(ValueError, f"^{expected}$"):
                    target.preflight(image, anchor, next_service=True)
                seal.assert_not_called()
            layout.assert_not_called()
            run.assert_not_called()
        anchor.open.assert_called_once_with("rb")
        self.assertEqual(ca_stream.requests, [8193])
        self.assertTrue(ca_stream.closed)
        if reaches_image:
            image.open.assert_called_once_with("rb")
            self.assertEqual(image_stream.requests, [target.FILE_SIZE + 1])
            self.assertTrue(image_stream.closed)
        else:
            image.open.assert_not_called()
            self.assertEqual(image_stream.requests, [])
            image_stream.close()
        self.assertEqual(output.getvalue(), "")

    def test_invalid_ca_stops_before_image_open(self):
        for length in (8191, 8193, 16384):
            with self.subTest(length=length):
                self.exercise(b"c" * length, 0, "unexpected Debian CA", False)

    def test_invalid_image_size_stops_before_snapshot(self):
        for length in (0, target.FILE_SIZE - 1, target.FILE_SIZE + 1, target.FILE_SIZE + 4096):
            with self.subTest(length=length):
                self.exercise(self.ca, length, "unexpected Debian GRUB file size", True)

    def test_exact_image_size_reaches_snapshot_boundary(self):
        self.exercise(self.ca, target.FILE_SIZE, None, True, reaches_snapshot=True)


if __name__ == "__main__":
    unittest.main()
