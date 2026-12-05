"""Offline descriptor/dispatch contract; no real signature or guest execution."""
import contextlib
import hashlib
import io
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import debian_grub_preflight as preflight


class SealedDispatchTest(unittest.TestCase):
    def test_profiles_use_verified_snapshot_after_path_replacement(self):
        data = b"synthetic EFI bytes"
        der = b"synthetic DER bytes"
        pem = b"synthetic PEM bytes"
        profiles = (
            ({}, None, ()),
            ({"map_only": True}, "debian-grub-map", ()),
            ({"large_arena": True}, "debian-grub-map", ("--large-arena",)),
            ({"map_only": True, "large_arena": True}, "debian-grub-map", ("--large-arena",)),
            ({"first_entry": True}, "debian-grub-entry", ("--large-arena",)),
            ({"extended_entry": True}, "debian-grub-entry", ("--extended-entry",)),
            ({"next_service": True}, "debian-grub-entry", ("--next-service",)),
        )
        for profile, tool, flags in profiles:
            with self.subTest(profile=profile), tempfile.TemporaryDirectory() as tmp:
                image = Path(tmp) / "image.efi"
                anchor = Path(tmp) / "ca.der"
                image.write_bytes(data)
                anchor.write_bytes(der)
                calls = []
                descriptors = []

                def run(command, *, pass_fds, check, timeout):
                    self.assertTrue(check)
                    self.assertEqual(timeout, 15)
                    if not calls:
                        cert, snapshot = pass_fds
                        descriptors.extend((cert, snapshot))
                        self.assertEqual(command, ["sbverify", "--cert",
                            f"/proc/self/fd/{cert}", f"/proc/self/fd/{snapshot}"])
                        self.assertEqual(os.pread(cert, len(pem) + 1, 0), pem)
                        self.assertEqual(os.pread(snapshot, len(data) + 1, 0), data)
                        replacement = image.with_name("replacement.efi")
                        replacement.write_bytes(b"changed source path")
                        replacement.replace(image)
                        anchor.unlink()
                    else:
                        self.assertEqual(len(calls), 1)
                        self.assertIsNotNone(tool)
                        snapshot = descriptors[1]
                        self.assertEqual(pass_fds, (snapshot,))
                        expected_tool = Path(preflight.__file__).resolve().parents[2] / "build" / tool
                        self.assertEqual(command, [expected_tool, str(snapshot), *flags])
                        self.assertEqual(os.pread(snapshot, len(data) + 1, 0), data)
                    calls.append(command)

                output = io.StringIO()
                digest = hashlib.sha256(data).hexdigest()
                with patch.multiple(preflight, FILE_SIZE=len(data), IMAGE_SHA=digest,
                                    CA_SHA=hashlib.sha256(der).hexdigest()), \
                     patch.object(preflight.ssl, "DER_cert_to_PEM_cert", return_value=pem.decode("ascii")) as convert, \
                     patch.object(preflight, "check_layout") as layout, \
                     patch.object(preflight.subprocess, "run", side_effect=run), \
                     contextlib.redirect_stdout(output):
                    preflight.preflight(image, anchor, **profile)
                convert.assert_called_once_with(der)
                layout.assert_called_once()
                self.assertEqual(len(calls), 1 if tool is None else 2)
                self.assertEqual(image.read_bytes(), b"changed source path")
                self.assertFalse(anchor.exists())
                self.assertIn(f"Preflight passed: {digest}", output.getvalue())
                for fd in descriptors:
                    with self.assertRaises(OSError):
                        os.fstat(fd)


if __name__ == "__main__":
    unittest.main()
