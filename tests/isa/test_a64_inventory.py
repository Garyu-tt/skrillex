# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from tools.isa.import_a64 import fixed_bits, inventory

def fixture():
    leaf={"_type":"Instruction.Instruction","name":"ADD","encoding":{"width":32,"values":[]},
          "operation_id":"add"}
    group={"_type":"Instruction.InstructionGroup","name":"integer","condition":{"feature":"example"},
           "encoding":{"width":32,"values":[]},"children":[leaf]}
    return {"_type":"Instruction.Instructions","instructions":[
        {"_type":"Instruction.InstructionSet","name":"A64","read_width":32,
         "encoding":{"width":32,"values":[]},"children":[group]}]}
class A64Tests(unittest.TestCase):
    def test_inheritance_and_determinism(self):
        data=fixture()
        first=inventory(data,{})
        self.assertEqual(first,inventory(data,{}))
        row=first["forms"][0]
        self.assertEqual(row["path"],["A64","integer","ADD"])
        self.assertEqual(len(row["encodings"]),3)
        self.assertEqual(row["conditions"],[{"feature":"example"}])
        self.assertEqual(row["target_state"],"unclassified")
    def test_profile_exclusions_respect_boolean_structure_and_identity(self):
        def feature(name):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_" + name}]}

        def binary(op, left, right):
            return {"_type": "AST.BinaryOp", "op": op, "left": left, "right": right}

        sve, sme, aes = map(feature, ("SVE", "SME", "AES"))
        cases = [(sve, "excluded"), (aes, "unclassified"),
                 (binary("&&", sve, aes), "excluded"),
                 (binary("||", sve, aes), "unclassified"),
                 (binary("||", sve, sme), "excluded"),
                 ({"_type": "AST.UnaryOp", "op": "!", "operand": sve}, "unclassified")]
        profile = {"capability_policy": {"excluded": ["SVE", "SME"]}}
        for condition, expected in cases:
            with self.subTest(condition=condition):
                doc = fixture()
                doc["instructions"][0]["children"][0]["condition"] = condition
                row = inventory(doc, profile)["forms"][0]
                self.assertEqual(row["target_state"], expected)
                self.assertEqual(row["id"], inventory(doc, {})["forms"][0]["id"])

    def test_fixed_bits_use_lsb_ranges_and_skip_advisory_bits(self):
        def encoding(start, bits, advisory):
            return {"values": [{"range": {"start": start, "width": len(bits)},
                                "value": {"value": f"'{bits}'"},
                                "should_be_mask": {"value": f"'{advisory}'"}}]}

        parent = encoding(27, "1x01", "0001")
        child = encoding(30, "11", "00")
        self.assertEqual(fixed_bits([parent, child]),
                         {"mask": 0xd0000000, "value": 0xc0000000})
        for invalid in (encoding(30, "0", "0"), encoding(31, "11", "00"),
                        encoding(0, "1?", "00"), encoding(0, "11", "0")):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                fixed_bits([parent, invalid])

    def test_bad_root(self):
        data=fixture()
        data["instructions"][0]["name"]="A32"
        with self.assertRaises(ValueError):
            inventory(data,{})
    def test_duplicate(self):
        data=fixture()
        children=data["instructions"][0]["children"]
        children.append(children[0])
        with self.assertRaises(ValueError):
            inventory(data,{})

class AluCatalogTests(unittest.TestCase):
    def test_reject_invalid_fixed_bits_and_profile_states(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': [name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        catalog = {'forms': rows}
        with redirect_stdout(StringIO()):
            verify(catalog, code, code)
            for row, word in zip(rows, words):
                for mask, value, state in ((-1, word, 'unclassified'),
                        (0x1ffffffff, word, 'unclassified'),
                        (True, bool(word & 1), 'unclassified'),
                        (1, float(word & 1), 'unclassified'),
                        (1.0, 1, 'unclassified'), (None, 0, 'unclassified'),
                        (0xffffffff, word, 'unknown'),
                        (0xffffffff, word, 'excluded'),
                        (0, 0, 'unclassified'), (1, 2, 'unclassified')):
                    with self.subTest(row=row['id'], mask=mask, value=value, state=state):
                        saved = row.copy()
                        try:
                            row.update(fixed_bits={'mask': mask, 'value': value}, target_state=state)
                            with self.assertRaises(ValueError):
                                verify(catalog, code, code)
                        finally:
                            row.update(saved)
            verify(catalog, code, code)

    def test_reject_missing_or_malformed_fixed_bit_metadata(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': [name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        catalog = {'forms': rows}
        with redirect_stdout(StringIO()):
            verify(catalog, code, code)
            for row, word in zip(rows, words):
                for replacement in (None, [], 0, 'bad', {}, {'mask': 0xffffffff},
                                    {'value': word}):
                    with self.subTest(row=row['id'], replacement=replacement):
                        saved = row['fixed_bits']
                        try:
                            row['fixed_bits'] = replacement
                            with self.assertRaisesRegex(ValueError, row['path'][-1]):
                                verify(catalog, code, code)
                        finally:
                            row['fixed_bits'] = saved
                for key in ('fixed_bits', 'target_state'):
                    with self.subTest(row=row['id'], missing=key):
                        saved = row.pop(key)
                        try:
                            with self.assertRaisesRegex(ValueError, row['path'][-1]):
                                verify(catalog, code, code)
                        finally:
                            row[key] = saved
            verify(catalog, code, code)

    def test_selected_form_ids_are_nonempty_and_unique(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': [name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        catalog = {'forms': rows}
        with redirect_stdout(StringIO()):
            verify(catalog, code, code)
            for row in rows:
                saved = row['id']
                for bad in (None, '', ' ', False, 42, [], {}):
                    with self.subTest(name=row['path'][-1], bad=bad):
                        try:
                            row['id'] = bad
                            with self.assertRaisesRegex(ValueError, row['path'][-1]):
                                verify(catalog, code, code)
                        finally:
                            row['id'] = saved
                with self.subTest(name=row['path'][-1], missing=True):
                    try:
                        del row['id']
                        with self.assertRaisesRegex(ValueError, row['path'][-1]):
                            verify(catalog, code, code)
                    finally:
                        row['id'] = saved
            for row in rows[1:]:
                saved = row['id']
                with self.subTest(name=row['path'][-1], duplicate=True):
                    try:
                        row['id'] = rows[0]['id']
                        with self.assertRaisesRegex(ValueError, row['path'][-1]):
                            verify(catalog, code, code)
                    finally:
                        row['id'] = saved
            verify(catalog, code, code)

    def test_selected_paths_are_structured_and_unambiguous(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        catalog = {'forms': rows}
        with redirect_stdout(StringIO()):
            verify(catalog, code, code)
            for bad in (None, [], {}, 'invalid', 1, [None], [''], [' ', 'name'], [1, 'name']):
                with self.subTest(path=bad), self.assertRaisesRegex(ValueError, r'form 0: invalid path'):
                    verify({'forms': [dict(rows[0], path=bad), *rows[1:]]}, code, code)
            for bad in (None, [], 1, {}):
                with self.subTest(row=bad), self.assertRaisesRegex(ValueError, r'form 0: invalid path'):
                    verify({'forms': [bad, *rows[1:]]}, code, code)
            for bad in (None, [], {}, {'forms': None}, {'forms': {}}, {'forms': 'bad'}):
                with self.subTest(catalog=bad), self.assertRaisesRegex(ValueError, 'invalid forms'):
                    verify(bad, code, code)
            for i, row in enumerate(rows):
                name = row['path'][-1]
                with self.subTest(missing=name), self.assertRaisesRegex(ValueError, name):
                    verify({'forms': rows[:i] + rows[i+1:]}, code, code)
                with self.subTest(duplicate=name), self.assertRaisesRegex(ValueError, name):
                    verify({'forms': [*rows, dict(row)]}, code, code)
            verify(catalog, code, code)

    def test_selected_form_ids_have_canonical_importer_format(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        bad_ids = ('a64:' + '0' * 23, 'a64:' + '0' * 25, 'a64:' + 'g' * 24,
                   'a64:' + 'A' * 24, 'x64:' + '0' * 24, 'a64:' + '0' * 24 + '\n',
                   ' a64:' + '0' * 24, 'a64:' + '0' * 12 + ' ' + '0' * 11,
                   'a64:' + '0' * 12 + '\0' + '0' * 11, 'a64:' + '0' * 23 + 'é')
        with redirect_stdout(StringIO()):
            verify({'forms': rows}, code, code)
            for i, row in enumerate(rows):
                for bad in bad_ids:
                    with self.subTest(name=row['path'][-1], bad=bad):
                        mutated = [dict(r, id=bad) if j == i else r for j, r in enumerate(rows)]
                        with self.assertRaisesRegex(ValueError, 'form ID'):
                            verify({'forms': mutated}, code, code)
            verify({'forms': rows}, code, code)

    def test_oracle_requires_equal_and_exact_length_bytes(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        catalog = {'forms': rows}
        output = StringIO()
        with redirect_stdout(output):
            verify(catalog, code, code)
        expected = output.getvalue()
        self.assertEqual(len(expected.splitlines()), len(words))
        def refuse(emitted, assembled):
            with redirect_stdout(StringIO()) as refused:
                with self.assertRaisesRegex(ValueError, 'emitter bytes differ'):
                    verify(catalog, emitted, assembled)
            self.assertEqual(refused.getvalue(), '')
        for i in range(len(code)):
            changed = code[:i] + bytes([code[i] ^ 1]) + code[i+1:]
            with self.subTest(offset=i, side='emitter'):
                refuse(changed, code)
            with self.subTest(offset=i, side='assembler'):
                refuse(code, changed)
        for bad in (b'', code[:-1], code[:-4], code + b'\0', code + b'\0' * 4):
            with self.subTest(length=len(bad)):
                refuse(bad, bad)
                refuse(bad, code)
                refuse(code, bad)
        with redirect_stdout(StringIO()) as retry:
            verify(catalog, code, code)
        self.assertEqual(retry.getvalue(), expected)

    def test_oracle_withholds_evidence_on_catalog_refusal(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        for i, row in enumerate(rows):
            others = rows[:i] + rows[i+1:]
            for kind, mutated in (
                    ('missing', others), ('duplicate', rows + [dict(row)]),
                    ('profile', rows[:i] + [dict(row, target_state='excluded')] + rows[i+1:]),
                    ('bits', rows[:i] + [dict(row, fixed_bits={'mask': 0xffffffff, 'value': words[i] ^ 1})] + rows[i+1:]),
                    ('id', rows[:i] + [dict(row, id='invalid')] + rows[i+1:])):
                with self.subTest(index=i, kind=kind), redirect_stdout(StringIO()) as out:
                    with self.assertRaisesRegex(ValueError, row['path'][-1]):
                        verify({'forms': mutated}, code, code)
                    self.assertEqual(out.getvalue(), '')
            with redirect_stdout(StringIO()) as retry:
                verify({'forms': rows}, code, code)
            self.assertEqual(retry.getvalue(), expected)

    def test_cli_rejects_duplicate_json_members_before_evidence(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        valid = json.dumps({'forms': rows})
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        last_id = json.dumps(rows[-1]['id'])
        variants = (
            ('forms', valid.replace('"forms":', '"forms": null, "forms":', 1)),
            ('id', valid.replace('"id": ' + last_id, '"id": null, "id": ' + last_id, 1)),
            ('id', valid.replace('"id": ' + last_id, r'"\u0069d": null, "id": ' + last_id, 1)),
            ('mask', valid.replace('"mask": 4294967295', '"mask": 0, "mask": 4294967295', 1)),
        )
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(code)
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_text(content, encoding='utf-8')
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, text=True, check=False)
            first = run(valid)
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(first.stdout, expected)
            for key, malformed in variants:
                with self.subTest(key=key, malformed=malformed):
                    self.assertNotEqual(malformed, valid)
                    result = run(malformed)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(result.stdout, '')
                    self.assertIn('duplicate catalog JSON member: ' + repr(key), result.stderr)
                retry = run(valid)
                self.assertEqual(retry.returncode, 0, retry.stderr)
                self.assertEqual(retry.stdout, expected)

    def test_cli_rejects_nonstandard_json_constants_before_evidence(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        valid = json.dumps({'forms': rows, 'metadata': {'sample': 'NaN', 'number': 1.5}})
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_text(content, encoding='utf-8')
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, text=True, check=False)
            for token in ('NaN', 'Infinity', '-Infinity'):
                for malformed in (
                    valid.replace('"number": 1.5', '"number": ' + token),
                    valid.replace('"target_state": "unclassified"',
                                  '"extra": ' + token + ', "target_state": "unclassified"', 1),
                ):
                    with self.subTest(token=token, malformed=malformed):
                        self.assertNotEqual(malformed, valid)
                        result = run(malformed)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('non-standard catalog JSON constant: ' + token, result.stderr)
                        retry = run(valid)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, expected)

    def test_cli_rejects_float_overflow_before_evidence(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        valid = json.dumps({'forms': rows, 'metadata': {'number': 1.5, 'sample': '1e999',
                            'finite': [1.7976931348623157e308, -1.25e-2, 0.0]}})
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_text(content, encoding='utf-8')
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, text=True, check=False)
            for token in ('1e999', '-1E999', '1.8e308'):
                for malformed in (
                    valid.replace('"number": 1.5', '"number": ' + token),
                    valid.replace('"target_state": "unclassified"',
                                  '"extra": [' + token + '], "target_state": "unclassified"', 1),
                ):
                    with self.subTest(token=token, malformed=malformed):
                        self.assertNotEqual(malformed, valid)
                        result = run(malformed)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('catalog JSON number exceeds finite float range', result.stderr)
                        retry = run(valid)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, expected)

    def test_cli_requires_utf8_catalog_before_evidence(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        valid = json.dumps({'forms': rows, 'metadata': 'é 🚀'}, ensure_ascii=False)
        good = valid.encode('utf-8')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_bytes(content)
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, text=True, check=False)
            for encoding, malformed in (
                    ('utf-16', valid.encode('utf-16')),
                    ('utf-16-le', valid.encode('utf-16-le')),
                    ('utf-16-be', valid.encode('utf-16-be')),
                    ('utf-32', valid.encode('utf-32')),
                    ('utf-32-le', valid.encode('utf-32-le')),
                    ('utf-32-be', valid.encode('utf-32-be')),
                    ('utf-8-sig', valid.encode('utf-8-sig')),
                    ('raw surrogate', good.replace('é'.encode(), b'\xed\xa0\x80')),
                    ('invalid utf8', good.replace('é'.encode(), b'\xff'))):
                with self.subTest(encoding=encoding):
                    result = run(malformed)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(result.stdout, '')
                retry = run(good)
                self.assertEqual(retry.returncode, 0, retry.stderr)
                self.assertEqual(retry.stdout, expected)

    def test_cli_rejects_unpaired_escaped_surrogates_before_evidence(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        valid = json.dumps({'forms': rows, 'metadata': {'🚀': ['é', '🚀', '\\ud800']}})
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_text(content, encoding='utf-8')
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, text=True, check=False)
            for token in (r'\ud800', r'\udbff', r'\udc00', r'\udfff', r'\udc00\ud800'):
                for malformed in (
                    valid.replace(r'"\ud83d\ude80":', '"' + token + '":', 1),
                    valid.replace(r'"\ud83d\ude80",', '"' + token + '",', 1),
                    valid.replace('"A64"', '"' + token + '"', 1),
                ):
                    with self.subTest(token=token, malformed=malformed):
                        self.assertNotEqual(malformed, valid)
                        result = run(malformed)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('catalog JSON contains an unpaired surrogate', result.stderr)
                        retry = run(valid)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, expected)

    def test_oracle_rejects_id_collision_with_unselected_form(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        for row in rows:
            unrelated = dict(row, path=['A64', 'UNSELECTED'])
            for mutated in ([unrelated] + rows, rows + [unrelated]):
                with self.subTest(id=row['id']), redirect_stdout(StringIO()) as out:
                    with self.assertRaisesRegex(ValueError, 'duplicate form ID'):
                        verify({'forms': mutated}, code, code)
                    self.assertEqual(out.getvalue(), '')
                with redirect_stdout(StringIO()) as retry:
                    verify({'forms': rows + [dict(unrelated, id='a64:' + 'f' * 24)]}, code, code)
                self.assertEqual(retry.getvalue(), expected)
