# SPDX-License-Identifier: GPL-3.0-or-later
"""Test the independent PC oracle without requiring SLEIGH or a native runner."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from tools.isa import factory_corpus


@unittest.skipUnless(all(shutil.which(tool) for tool in ('as', 'objcopy', 'objdump')),
                     'requires GNU x86 binutils')
class FactoryCorpusLengths(unittest.TestCase):
    def run_corpus(self, mutate=None):
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            lengths, seen = [], []

            def decode(raw):
                if len(raw) != 15:
                    raise factory_corpus.Unsupported('negative control')
                if not lengths:
                    listing = subprocess.check_output(
                        ['objdump', '-d', '--insn-width=16', str(out / 'corpus.o')], text=True)
                    for line in listing.splitlines():
                        match = re.match(r'\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)', line)
                        if match and int(match[1], 16) % 16 == 0:
                            lengths.append(len(match[2].split()))
                length = lengths[len(seen)]
                seen.append(length)
                return {'length': mutate(length) if mutate and len(seen) == 1 else length}

            with patch.object(factory_corpus, 'compile_one', decode), \
                 patch.object(factory_corpus, 'render_c', return_value=''), redirect_stdout(io.StringIO()):
                factory_corpus.build(out)
            self.assertEqual(len(seen), 58)
            self.assertEqual(list((out / 'lengths.bin').read_bytes()), lengths)

    def test_assembler_lengths_match_disassembly(self):
        self.run_corpus()

    def test_wrong_decoder_lengths_fail_before_rendering(self):
        for name, mutate in [('long', lambda n: n+1), ('short', lambda n: n-1),
                             ('float', float), ('bool', bool), ('zero', lambda n: 0),
                             ('oversized', lambda n: 16)]:
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'decoded length mismatch'):
                self.run_corpus(mutate)


if __name__ == '__main__':
    unittest.main()
