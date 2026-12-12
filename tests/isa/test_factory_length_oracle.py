# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the assembler-length gate with injected decoder results."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.isa import factory_corpus


@unittest.skipUnless(all(shutil.which(x) for x in ('as', 'objcopy', 'objdump')),
                     'GNU x86 binutils required')
class FactoryLengthOracleTests(unittest.TestCase):
    def test_wrong_decoder_lengths_stop_before_rendering(self):
        # GNU as encodes the first case, mov al,cl, in two bytes.
        for wrong in (0, 1, 3, 16, -1, True, 2.0):
            with self.subTest(length=wrong), tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp)
                with patch.object(factory_corpus, 'compile_one', return_value={'length': wrong}), \
                     patch.object(factory_corpus, 'render_c') as render:
                    with self.assertRaisesRegex(ValueError, r'decoded length mismatch: mov al,cl'):
                        factory_corpus.build(out)
                    render.assert_not_called()
                self.assertEqual((out / 'lengths.bin').read_bytes()[0], 2)
                self.assertFalse((out / 'generated.c').exists())

    def test_every_slot_matches_independent_disassembly(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            lengths = []
            calls = 0
            negatives = []

            def decode(code):
                nonlocal calls
                if not lengths:
                    listing = subprocess.check_output(
                        ['objdump', '-d', '-Mintel', '--insn-width=16', str(out / 'corpus.o')],
                        text=True)
                    for line in listing.splitlines():
                        match = re.match(r'^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2}\s+)+)', line)
                        if match and int(match[1], 16) % 16 == 0:
                            self.assertEqual(int(match[1], 16), 16 * len(lengths))
                            lengths.append(len(match[2].split()))
                if calls == len(lengths):
                    negatives.append(code.hex())
                    raise factory_corpus.Unsupported('negative control')
                slot = (out / 'corpus.bin').read_bytes()[16*calls:16*calls+15]
                self.assertEqual(code, slot)
                result = {'length': lengths[calls]}
                calls += 1
                return result

            with patch.object(factory_corpus, 'compile_one', side_effect=decode), \
                 patch.object(factory_corpus, 'render_c', return_value='/* mock candidate */') as render:
                factory_corpus.build(out)
            self.assertEqual(calls, 58)
            self.assertEqual(negatives, ['488b01', 'c3', '0f20c0', '4801c8'])
            self.assertEqual(render.call_count, calls)
            self.assertEqual(list((out / 'lengths.bin').read_bytes()), lengths)
            rows = re.findall(r'\{candidate_\d+,UINT64_C\(\d+\),UINT64_C\(\d+\),(\d+),',
                              (out / 'generated.c').read_text())
            self.assertEqual([int(n) for n in rows], lengths)


if __name__ == '__main__':
    unittest.main()
