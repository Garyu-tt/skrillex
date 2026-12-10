# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from check_a64_alu_catalog import cases


class CombinedCatalogBoundary(unittest.TestCase):
    def test_global_ids_and_json_scalar_constraints(self):
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'} for (name, _), word in zip(cases(), words)]
        extra = {'path': ['A64', 'unselected'], 'id': 'a64:' + 'f' * 24}
        valid = {'forms': rows + [extra], 'metadata': {'label': '😀', 'number': 1.25}}
        text = json.dumps(valid, ensure_ascii=True)
        checker = Path(__file__).with_name('check_a64_alu_catalog.py')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, emitted, assembled = (root / name for name in ('catalog.json', 'emitted', 'assembled'))
            emitted.write_bytes(code)
            assembled.write_bytes(code)

            def run(content):
                catalog.write_bytes(content)
                return subprocess.run([sys.executable, str(checker), str(catalog), str(emitted), str(assembled)],
                                      capture_output=True, timeout=10)

            first = run(text.encode('utf-8'))
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(len(first.stdout.splitlines()), len(words))
            invalid = [text.replace('1.25', token) for token in ('1e999', '-1e999', 'NaN', 'Infinity')]
            invalid += [text.replace('label', r'\ud800'), text.replace(r'\ud83d\ude00', r'\udfff'),
                        text.replace('unselected', r'\ud800'), text.replace(extra['id'], rows[0]['id'])]
            payloads = [item.encode('utf-8') for item in invalid]
            payloads += [text.encode('utf-16'), text.encode('utf-32'), b'\xef\xbb\xbf' + text.encode()]
            for index, payload in enumerate(payloads):
                with self.subTest(index=index):
                    refusal = run(payload)
                    self.assertNotEqual(refusal.returncode, 0)
                    self.assertEqual(refusal.stdout, b'')
                    retry = run(text.encode('utf-8'))
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stdout, first.stdout)
