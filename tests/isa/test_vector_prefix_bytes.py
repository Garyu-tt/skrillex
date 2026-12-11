# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression for the fixed vector oracle's pre-alignment length guard."""
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile
import unittest

from check_vector_prefix_bytes import assembly_source, vectors


@unittest.skipUnless(platform.machine().lower() in ("x86_64", "amd64")
                     and shutil.which("as") and shutil.which("objcopy"),
                     "requires x86-64 GNU binutils")
class VectorAssemblyLengthTests(unittest.TestCase):
    def test_exact_length_before_zero_padding(self):
        cases = list(vectors())
        self.assertTrue(cases)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)

            def assemble(source):
                return subprocess.run(["as", "--64", "-o", root / "oracle.o", "-"],
                                      input=source, text=True, capture_output=True)

            def binary():
                subprocess.run(["objcopy", "-O", "binary", "-j", ".text",
                                root / "oracle.o", root / "oracle.bin"], check=True)
                return (root / "oracle.bin").read_bytes()

            def unguarded(rows):
                return ".text\n" + "".join(asm + "\n.balign 16,0\n" for asm, *_ in rows)

            result = assemble(unguarded(cases))
            self.assertEqual(result.returncode, 0, result.stderr)
            expected = binary()
            result = assemble(assembly_source(cases))
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(binary(), expected)
            self.assertEqual(len(expected), 16 * len(cases))
            for index, case in enumerate(cases):
                with self.subTest(index=index, asm=case[0]):
                    changed = cases.copy()
                    changed[index] = (case[0] + "\n.byte 0", *case[1:])
                    result = assemble(unguarded(changed))
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(binary(), expected)
                    result = assemble(assembly_source(changed))
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(f"unexpected instruction length in vector case {index}",
                                  result.stderr)
