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
        rows = [{'path': [name], 'id': 'synthetic-' + name,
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
        rows = [{'path': [name], 'id': 'synthetic-' + name,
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
        rows = [{'path': [name], 'id': 'synthetic-' + name,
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
        rows = [{'path': ['A64', name], 'id': 'synthetic-' + name,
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

    def test_failed_alu_oracle_does_not_publish_partial_evidence(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': 'synthetic-' + name,
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        for i, row in enumerate(rows):
            name = row['path'][-1]
            variants = [rows[:i] + rows[i+1:], [*rows, dict(row)]]
            for change in ({'id': ''}, {'target_state': 'wrong'}, {'fixed_bits': None}):
                variants.append([*rows[:i], dict(row, **change), *rows[i+1:]])
            if i:
                variants.append([*rows[:i], dict(row, id=rows[0]['id']), *rows[i+1:]])
            for j, invalid in enumerate(variants):
                output = StringIO()
                with self.subTest(name=name, variant=j), redirect_stdout(output):
                    with self.assertRaisesRegex(ValueError, name):
                        verify({'forms': invalid}, code, code)
                    self.assertEqual(output.getvalue(), '')
        output = StringIO()
        with redirect_stdout(output):
            verify({'forms': rows}, code, code)
        expected = [f"{row['id']} {row['path'][-1]} {word:08x}"
                    for row, word in zip(rows, words)]
        self.assertEqual(output.getvalue().splitlines(), expected)
