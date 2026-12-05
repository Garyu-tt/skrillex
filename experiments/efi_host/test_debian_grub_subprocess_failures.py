"""Offline preflight orchestration tests; no signed package or guest runner required."""
import contextlib
import hashlib
import io
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import debian_grub_preflight as grub


@unittest.skipUnless(hasattr(os, 'memfd_create'), 'Linux memfd required')
class PreflightSubprocessTests(unittest.TestCase):
    def test_failures_close_snapshots_and_prevent_success(self):
        data, der = b'synthetic image', b'synthetic certificate'
        digest = hashlib.sha256(data).hexdigest()
        with tempfile.TemporaryDirectory() as tmp:
            image, ca = Path(tmp) / 'image.efi', Path(tmp) / 'ca.der'
            image.write_bytes(data)
            ca.write_bytes(der)
            for scenario in ('signature', 'signature-timeout', 'digest', 'guest', 'ok'):
                with self.subTest(scenario=scenario):
                    calls, streams = [], []
                    output = io.StringIO()
                    real_seal = grub.sealed_file

                    def seal(name, payload):
                        stream = real_seal(name, payload)
                        streams.append(stream)
                        return stream

                    def run(command, *, pass_fds, check, timeout):
                        calls.append(command)
                        self.assertTrue(check)
                        self.assertEqual(timeout, 15)
                        if len(calls) == 1:
                            self.assertEqual(command[0], 'sbverify')
                            self.assertEqual(pass_fds, (streams[1].fileno(), streams[0].fileno()))
                            self.assertEqual(os.pread(pass_fds[1], len(data), 0), data)
                            if scenario == 'signature':
                                raise subprocess.CalledProcessError(1, command)
                            if scenario == 'signature-timeout':
                                raise subprocess.TimeoutExpired(command, timeout)
                        else:
                            self.assertEqual(Path(command[0]).name, 'debian-grub-entry')
                            self.assertEqual(command[1:], [str(streams[0].fileno()), '--next-service'])
                            self.assertEqual(pass_fds, (streams[0].fileno(),))
                            self.assertEqual(os.pread(pass_fds[0], len(data), 0), data)
                            if scenario == 'guest':
                                raise subprocess.CalledProcessError(2, command)

                    expected = {'signature': subprocess.CalledProcessError,
                                'signature-timeout': subprocess.TimeoutExpired,
                                'digest': ValueError,
                                'guest': subprocess.CalledProcessError}.get(scenario)
                    with patch.multiple(grub, FILE_SIZE=len(data),
                                        CA_SHA=hashlib.sha256(der).hexdigest(),
                                        IMAGE_SHA='0'*64 if scenario == 'digest' else digest), \
                         patch.object(grub, 'check_layout') as layout, \
                         patch.object(grub.ssl, 'DER_cert_to_PEM_cert', return_value='synthetic PEM'), \
                         patch.object(grub, 'sealed_file', side_effect=seal), \
                         patch.object(grub.subprocess, 'run', side_effect=run), \
                         contextlib.redirect_stdout(output):
                        if expected:
                            with self.assertRaises(expected):
                                grub.preflight(image, ca, next_service=True)
                        else:
                            grub.preflight(image, ca, next_service=True)
                        layout.assert_called_once()
                    self.assertEqual(len(calls), 2 if scenario in ('guest', 'ok') else 1)
                    self.assertEqual(len(streams), 2)
                    self.assertTrue(all(stream.closed for stream in streams))
                    if expected:
                        self.assertEqual(output.getvalue(), '')
                    else:
                        self.assertIn('Preflight passed: ' + digest, output.getvalue())


if __name__ == '__main__':
    unittest.main()
