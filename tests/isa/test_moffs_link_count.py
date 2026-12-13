# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject aliased tool outputs even when their bytes are correct."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from check_moffs_bytes import verify
from test_moffs_oracle import forms


@unittest.skipUnless(shutil.which("as") and shutil.which("objcopy"), "GNU binutils required")
class MoffsLinkCountTests(unittest.TestCase):
    def test_real_single_link_outputs(self):
        verify(forms())

    def test_hardlinked_outputs_fail_even_with_correct_bytes(self):
        real_run = subprocess.run
        for tool in ("as", "objcopy"):
            for ordinal in (1, 40):
                with self.subTest(tool=tool, ordinal=ordinal), tempfile.TemporaryDirectory() as external:
                    saved = Path(external) / "external-output"
                    seen = 0
                    produced = []
                    expected = []

                    def run(args, **kwargs):
                        nonlocal seen
                        result = real_run(args, **kwargs)
                        if args[0] == tool:
                            seen += 1
                            if seen == ordinal:
                                output = Path(args[args.index("-o") + 1] if tool == "as" else args[-1])
                                output.replace(saved)
                                os.link(saved, output)
                                produced.append(output)
                                expected.append(saved.read_bytes())
                        return result

                    with patch("check_moffs_bytes.subprocess.run", side_effect=run):
                        with self.assertRaisesRegex(ValueError, tool + " produced no fresh output"):
                            verify(forms())
                    self.assertEqual(seen, ordinal)
                    self.assertEqual(len(produced), 1)
                    self.assertFalse(produced[0].parent.exists())
                    self.assertEqual(saved.read_bytes(), expected[0])
                    self.assertEqual(saved.stat().st_nlink, 1)
