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

    def test_inherited_profile_conditions_do_not_leak_across_siblings(self):
        from copy import deepcopy
        def feature(name):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_" + name}]}
        root_condition, group_condition, leaf_condition = map(feature, ("ROOT", "GROUP", "LEAF"))
        def leaf(name, condition=None):
            return {"_type": "Instruction.Instruction", "name": name, "condition": condition}
        group = {"_type": "Instruction.InstructionGroup", "name": "g", "condition": group_condition,
                 "children": [leaf("a", leaf_condition), leaf("b")]}
        root = {"_type": "Instruction.InstructionSet", "name": "A64", "read_width": 32,
                "condition": root_condition, "children": [group, leaf("c")]}
        doc = {"_type": "Instruction.Instructions", "instructions": [root]}
        original = deepcopy(doc)
        required = {"a": [root_condition, group_condition, leaf_condition],
                    "b": [root_condition, group_condition], "c": [root_condition]}
        baseline = {row["path"][-1]: row for row in inventory(doc, {})["forms"]}
        for bits in range(8):
            excluded = [name for i, name in enumerate(("ROOT", "GROUP", "LEAF")) if bits & (1 << i)]
            profile = {"capability_policy": {"excluded": excluded}}
            for reverse in (False, True):
                candidate = deepcopy(doc)
                if reverse:
                    candidate["instructions"][0]["children"].reverse()
                    candidate["instructions"][0]["children"][1]["children"].reverse()
                rows = {row["path"][-1]: row for row in inventory(candidate, profile)["forms"]}
                self.assertEqual(set(rows), set(required))
                for name, conditions in required.items():
                    with self.subTest(bits=bits, reverse=reverse, name=name):
                        expected = "excluded" if any(c["arguments"][0]["value"][5:] in excluded
                                                     for c in conditions) else "unclassified"
                        self.assertEqual(rows[name], dict(baseline[name], conditions=conditions,
                                                         target_state=expected))
                self.assertEqual(doc, original)
        self.assertEqual(inventory(doc, {})["forms"], sorted(baseline.values(), key=lambda row: row["id"]))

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

    def test_nested_node_identity_requires_string_kind_and_name(self):
        expected = inventory(fixture(), {})
        for depth in (1, 2):
            for key, diagnostic in (("_type", "unknown instruction node"),
                                    ("name", "invalid A64 node name")):
                for value in (None, False, 1, [], {}):
                    with self.subTest(depth=depth, key=key, value=value):
                        doc = fixture()
                        node = doc["instructions"][0]
                        for _ in range(depth):
                            node = node["children"][0]
                        node[key] = value
                        with self.assertRaisesRegex(ValueError, diagnostic):
                            inventory(doc, {})
                with self.subTest(depth=depth, key=key, missing=True):
                    doc = fixture()
                    node = doc["instructions"][0]
                    for _ in range(depth):
                        node = node["children"][0]
                    del node[key]
                    with self.assertRaisesRegex(ValueError, diagnostic):
                        inventory(doc, {})
        self.assertEqual(inventory(fixture(), {}), expected)

    def test_nested_node_names_must_be_strings(self):
        expected = inventory(fixture(), {})
        for depth in (1, 2):
            for name in (None, False, True, 0, 1, 1.5, [], {}, ["ADD"], {"name": "ADD"}):
                with self.subTest(depth=depth, name=name):
                    doc = fixture()
                    node = doc["instructions"][0]
                    for _ in range(depth):
                        node = node["children"][0]
                    node["name"] = name
                    with self.assertRaisesRegex(ValueError, "invalid A64 node name"):
                        inventory(doc, {})
            doc = fixture()
            node = doc["instructions"][0]
            for _ in range(depth):
                node = node["children"][0]
            del node["name"]
            with self.assertRaisesRegex(ValueError, "invalid A64 node name"):
                inventory(doc, {})
        self.assertEqual(inventory(fixture(), {}), expected)

    def test_encoding_values_must_be_lists_of_objects(self):
        expected = inventory(fixture(), {})
        bad = (False, 1, "", [], {}, {"values": None}, {"values": False},
               {"values": 1}, {"values": ""}, {"values": {}},
               {"values": [None]}, {"values": [1]}, {"values": ["field"]})
        for encoding in bad:
            with self.subTest(encoding=encoding), self.assertRaisesRegex(ValueError, "invalid A64 encoding container"):
                fixed_bits([encoding])
            for depth in range(3):
                with self.subTest(encoding=encoding, depth=depth):
                    doc = fixture()
                    node = doc["instructions"][0]
                    for _ in range(depth):
                        node = node["children"][0]
                    node["encoding"] = encoding
                    with self.assertRaisesRegex(ValueError, "invalid A64 encoding container"):
                        inventory(doc, {})
        self.assertEqual(fixed_bits([{"values": []}]), {"mask": 0, "value": 0})
        self.assertEqual(inventory(fixture(), {}), expected)

    def test_children_must_be_lists_of_objects(self):
        expected = inventory(fixture(), {})
        for depth in range(3):
            for children in (None, False, 1, "", {}, [None], [True], [1], ["ADD"], [[]]):
                with self.subTest(depth=depth, children=children):
                    doc = fixture()
                    node = doc["instructions"][0]
                    for _ in range(depth):
                        node = node["children"][0]
                    node["children"] = children
                    with self.assertRaisesRegex(ValueError, "invalid A64 children"):
                        inventory(doc, {})
        doc = fixture()
        doc["instructions"][0]["children"][0]["children"][0]["children"] = []
        self.assertEqual(inventory(doc, {})["forms"], expected["forms"])
        self.assertEqual(inventory(fixture(), {}), expected)

    def test_operation_id_shape_and_inheritance(self):
        from copy import deepcopy
        def leaf(name, **extra):
            return dict(_type="Instruction.Instruction", name=name, **extra)
        group = dict(_type="Instruction.InstructionGroup", name="group", operation_id="group-op",
                     children=[leaf("missing"), leaf("null", operation_id=None),
                               leaf("empty", operation_id=""), leaf("override", operation_id="leaf-op")])
        root = dict(_type="Instruction.InstructionSet", name="A64", read_width=32,
                    operation_id="root-op", children=[group, leaf("sibling")])
        doc = dict(_type="Instruction.Instructions", instructions=[root])
        expected = inventory(doc, {})
        operations = {row["path"][-1]: row["operation"] for row in expected["forms"]}
        self.assertEqual(operations, {"missing":"group-op", "null":"group-op", "empty":"group-op",
                                     "override":"leaf-op", "sibling":"root-op"})
        for depth in range(3):
            for invalid in (False, True, 0, 1, 1.5, [], {}, ["op"], {"id":"op"}):
                with self.subTest(depth=depth, invalid=invalid):
                    changed = deepcopy(doc)
                    node = changed["instructions"][0]
                    for _ in range(depth):
                        node = node["children"][0]
                    node["operation_id"] = invalid
                    with self.assertRaisesRegex(ValueError, "invalid A64 operation_id"):
                        inventory(changed, {})
                    self.assertEqual(inventory(doc, {}), expected)
        reverse = deepcopy(doc)
        reverse["instructions"][0]["children"].reverse()
        reverse["instructions"][0]["children"][1]["children"].reverse()
        self.assertEqual(inventory(reverse, {})["forms"], expected["forms"])

    def test_a64_root_must_be_instruction_set(self):
        expected = inventory(fixture(), {})
        for kind in ("Instruction.InstructionGroup", "Instruction.Instruction",
                     "Instruction.InstructionAlias", "Instruction.InstructionInstance",
                     "unknown", None, [], {}):
            with self.subTest(kind=kind):
                doc = fixture()
                doc["instructions"][0]["_type"] = kind
                with self.assertRaisesRegex(ValueError, "expected exactly one 32-bit A64 root"):
                    inventory(doc, {})
        doc = fixture()
        del doc["instructions"][0]["_type"]
        with self.assertRaisesRegex(ValueError, "expected exactly one 32-bit A64 root"):
            inventory(doc, {})
        self.assertEqual(inventory(fixture(), {}), expected)

    def test_root_width_must_be_an_integer(self):
        expected = inventory(fixture(), {})
        for width in (32.0, 31, 33, True, False, "32", None, [], {}):
            with self.subTest(width=width):
                data = fixture()
                data["instructions"][0]["read_width"] = width
                with self.assertRaisesRegex(ValueError, "expected exactly one 32-bit A64 root"):
                    inventory(data, {})
        self.assertEqual(inventory(fixture(), {}), expected)

    def test_instruction_roots_container_shape(self):
        expected = inventory(fixture(), {})
        for document in (None, True, 1, "", [], {}, {"_type": "Instruction.Instructions"}):
            with self.subTest(document=document), self.assertRaisesRegex(ValueError, "unexpected AARCHMRS schema"):
                inventory(document, {})
        root = fixture()["instructions"][0]
        for nodes in (None, True, 1, "A64", {}, [None, root], [root, False], [root, []], [root, "A32"]):
            with self.subTest(nodes=nodes), self.assertRaisesRegex(ValueError, "unexpected AARCHMRS schema"):
                inventory(dict(fixture(), instructions=nodes), {})
        for nodes in ([], [root, root]):
            with self.subTest(nodes=nodes), self.assertRaisesRegex(ValueError, "expected exactly one 32-bit A64 root"):
                inventory(dict(fixture(), instructions=nodes), {})
        for nodes in ([{"name": "A32"}, root], [root, {"name": "A32"}]):
            result = inventory(dict(fixture(), instructions=nodes), {})
            self.assertEqual(result["forms"], expected["forms"])
        self.assertEqual(inventory(fixture(), {}), expected)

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

    def test_fixed_bits_reject_noninteger_ranges_and_nonstring_patterns(self):
        def encoding(start, width, pattern="'1'", advisory="'0'"):
            return {"values": [{"range": {"start": start, "width": width},
                                "value": {"value": pattern}, "should_be_mask": {"value": advisory}}]}

        bad = [encoding(v, 1) for v in (True, False, 0.0, 0.5, "0", None, [], {})]
        bad += [encoding(0, v) for v in (True, False, 1.0, 1.5, "1", None, [], {})]
        bad += [encoding(0, 1, v) for v in (None, 1, True, [], {})]
        bad += [encoding(0, 1, "'1'", v) for v in (None, 1, True, [], {})]
        for case in bad:
            with self.subTest(case=case), self.assertRaisesRegex(ValueError, "invalid A64 encoding range or bit pattern"):
                fixed_bits([case])
        for start in range(32):
            for width in range(1, 33 - start):
                mask = ((1 << width) - 1) << start
                for digits, soft, expected in (("1", "0", mask), ("x", "0", 0), ("1", "1", 0)):
                    with self.subTest(start=start, width=width, digits=digits, soft=soft):
                        self.assertEqual(
                            fixed_bits([encoding(start, width, "'" + digits * width + "'", "'" + soft * width + "'")]),
                            {"mask": expected, "value": expected})


    def test_inherited_fixed_bit_overlap_matrix(self):
        # Explicit expected contribution: wildcard and advisory bits never constrain the opcode.
        states = [("0", "0", 0), ("1", "0", 1), ("x", "0", None),
                  ("0", "1", None), ("1", "1", None), ("x", "1", None)]

        def encoding(bit, state):
            digit, advisory, _ = state
            return {"values": [{"range": {"start": bit, "width": 1},
                                "value": {"value": f"'{digit}'"},
                                "should_be_mask": {"value": f"'{advisory}'"}}]}

        for bit in range(32):
            for parent in states:
                for child in states:
                    with self.subTest(bit=bit, parent=parent, child=child):
                        pair = [encoding(bit, parent), encoding(bit, child)]
                        hard = {v for v in (parent[2], child[2]) if v is not None}
                        if len(hard) == 2:
                            with self.assertRaisesRegex(ValueError, "contradictory inherited A64 encoding"):
                                fixed_bits(pair)
                        else:
                            mask = (1 << bit) if hard else 0
                            value = (1 << bit) if hard == {1} else 0
                            self.assertEqual(fixed_bits(pair), {"mask": mask, "value": value})



    def test_malformed_evaluated_predicates_have_explicit_schema_errors(self):
        def feature(args):
            return {"_type": "AST.Function", "name": "IsFeatureImplemented", "arguments": args}

        sve = {"_type": "AST.Identifier", "value": "FEAT_SVE"}
        valid = feature([sve])
        cases = [False, 1, "FEAT_SVE", [],
                 feature(None), feature("FEAT_SVE"), feature({}), feature([None]),
                 feature(["FEAT_SVE"]), feature([{"_type": "AST.Identifier", "value": []}]),
                 {"_type": "AST.BinaryOp", "left": valid, "right": valid},
                 {"_type": "AST.BinaryOp", "op": None, "left": valid, "right": valid},
                 {"_type": "AST.BinaryOp", "op": "&&", "left": valid},
                 {"_type": "AST.BinaryOp", "op": "||", "left": None, "right": valid}]
        profile = {"capability_policy": {"excluded": ["SVE"]}}
        for condition in cases:
            with self.subTest(condition=condition):
                doc = fixture()
                doc["instructions"][0]["children"][0]["condition"] = condition
                with self.assertRaisesRegex(ValueError, "invalid AARCHMRS predicate"):
                    inventory(doc, profile)
        for condition, state in [(valid, "excluded"),
                                 (feature([{"_type": "AST.Other"}]), "unclassified"),
                                 (feature([]), "unclassified"),
                                 ({"_type": "AST.Bool", "value": False}, "excluded"),
                                 ({"_type": "AST.Bool", "value": True}, "unclassified"),
                                 ({"_type": "AST.Unknown"}, "unclassified"),
                                 ({"_type": "AST.BinaryOp", "op": "==", "left": valid,
                                   "right": valid}, "unclassified")]:
            with self.subTest(condition=condition):
                doc = fixture()
                doc["instructions"][0]["children"][0]["condition"] = condition
                self.assertEqual(inventory(doc, profile)["forms"][0]["target_state"], state)

    def test_exclusion_does_not_mask_malformed_inherited_condition(self):
        excluded = {"_type": "AST.Function", "name": "IsFeatureImplemented",
                    "arguments": [{"_type": "AST.Identifier", "value": "FEAT_SVE"}]}
        profile = {"capability_policy": {"excluded": ["SVE"]}}

        def document(first, second):
            return {"_type": "Instruction.Instructions", "instructions": [
                {"_type": "Instruction.InstructionSet", "name": "A64", "read_width": 32,
                 "condition": first, "children": [
                    {"_type": "Instruction.InstructionGroup", "name": "group",
                     "condition": second, "children": [
                        {"_type": "Instruction.Instruction", "name": "ADD"}]}]}]}

        for malformed in (False, [], {"_type": "AST.BinaryOp", "op": "&&"},
                          {"_type": "AST.Function", "name": "IsFeatureImplemented", "arguments": None}):
            for first, second in ((excluded, malformed), (malformed, excluded)):
                with self.subTest(first=first, second=second):
                    with self.assertRaisesRegex(ValueError, "invalid AARCHMRS predicate"):
                        inventory(document(first, second), profile)
        unknown = {"_type": "AST.Unknown"}
        for first, second in ((excluded, unknown), (unknown, excluded)):
            with self.subTest(first=first, second=second):
                doc = document(first, second)
                row = inventory(doc, profile)["forms"][0]
                control = inventory(doc, {})["forms"][0]
                self.assertEqual(row["target_state"], "excluded")
                self.assertEqual(control["target_state"], "unclassified")
                self.assertEqual(row["id"], control["id"])

class AluCatalogTests(unittest.TestCase):
    def test_reject_invalid_fixed_bits_and_profile_states(self):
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
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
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
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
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
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        rows[-1]['metadata'] = ['PLACEHOLDER']
        valid = json.dumps({'forms': rows, 'metadata': 'PLACEHOLDER'})
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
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
            for token in ('NaN', 'Infinity', '-Infinity'):
                for target in ('["PLACEHOLDER"]', '"metadata": "PLACEHOLDER"'):
                    replacement = '[' + token + ']' if target.startswith('[') else '"metadata": ' + token
                    malformed = valid.replace(target, replacement, 1)
                    with self.subTest(token=token, target=target):
                        self.assertNotEqual(malformed, valid)
                        result = run(malformed)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('invalid catalog JSON constant: ' + token, result.stderr)
                    retry = run(valid)
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stdout, expected)
            quoted = run(valid.replace('"PLACEHOLDER"', '"NaN"'))
            self.assertEqual(quoted.returncode, 0, quoted.stderr)
            self.assertEqual(quoted.stdout, expected)

    def test_cli_requires_utf8_catalog_without_bom(self):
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
        valid = json.dumps({'forms': rows, 'metadata': 'é'}, ensure_ascii=False)
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words)).encode('ascii')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_bytes(content)
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, check=False)
            first = run(valid.encode('utf-8'))
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(first.stdout.splitlines(), expected.splitlines())
            for encoding in ('utf-8-sig', 'utf-16', 'utf-16-le', 'utf-16-be',
                             'utf-32', 'utf-32-le', 'utf-32-be'):
                with self.subTest(encoding=encoding):
                    result = run(valid.encode(encoding))
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(result.stdout, b'')
                    retry = run(valid.encode('utf-8'))
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stdout, first.stdout)

    def test_catalog_ids_are_canonical_and_unique_even_for_unselected_forms(self):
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
        extra = {'path': ['A64', 'unselected'], 'id': 'a64:' + 'f' * 24}
        other = {'path': ['A64', 'other'], 'id': 'a64:' + 'e' * 24}
        def run(forms):
            output = StringIO()
            with redirect_stdout(output):
                verify({'forms': forms}, code, code)
            return output.getvalue()
        valid = rows + [extra, other]
        expected = run(rows)
        self.assertEqual(run(valid), expected)
        for bad in [None, True, 1, '', 'a64:' + 'F' * 24, extra['id'] + '\n', rows[0]['id'], other['id']]:
            for position in (0, len(rows)):
                with self.subTest(bad=bad, position=position):
                    corrupted = rows[:position] + [dict(extra, id=bad)] + rows[position:] + [other]
                    output = StringIO()
                    with redirect_stdout(output), self.assertRaisesRegex(ValueError, 'form ID'):
                        verify({'forms': corrupted}, code, code)
                    self.assertEqual(output.getvalue(), '')
                    self.assertEqual(run(valid), expected)
        output = StringIO()
        with redirect_stdout(output), self.assertRaisesRegex(ValueError, 'form ID'):
            verify({'forms': rows + [{'path': extra['path']}]}, code, code)
        self.assertEqual(output.getvalue(), '')
        self.assertEqual(run(valid), expected)

    def test_catalog_path_components_must_be_unicode_scalar_strings(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases, __file__ as checker
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', 'group\U0001f680', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        extra = {'path': ['A64', 'other'], 'id': 'a64:' + 'f' * 24}
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, emitted, assembled = (root / name for name in ('catalog.json', 'emitted.bin', 'assembled.bin'))
            emitted.write_bytes(code)
            assembled.write_bytes(code)
            def run(forms, ascii_only=True):
                catalog.write_text(json.dumps({'forms': forms}, ensure_ascii=ascii_only), encoding='utf-8')
                return subprocess.run([sys.executable, checker, str(catalog), str(emitted), str(assembled)],
                                      capture_output=True, timeout=10)
            valid = rows + [extra]
            first = run(valid)
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(run(valid, False).stdout, first.stdout)
            for part in ('\ud800', '\udfff', 'prefix\ud800suffix', '\udfff\ud800'):
                for index, component in ((0, 1), (9, 1), (10, 1)):
                    with self.subTest(part=repr(part), index=index):
                        changed = [dict(row, path=list(row['path'])) for row in valid]
                        changed[index]['path'][component] = part
                        rejected = run(changed)
                        self.assertNotEqual(rejected.returncode, 0)
                        self.assertEqual(rejected.stdout, b'')
                        self.assertIn(b'invalid path', rejected.stderr)
                        retry = run(valid)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, first.stdout)

    def test_oracle_refuses_ambiguous_leaf_names_with_distinct_ids(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', 'original', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        for row in rows:
            # Different canonical-format ID and ancestor, same selected leaf.
            duplicate = dict(row, id='a64:' + 'f' * 24,
                             path=['A64', 'alternative', row['path'][-1]])
            for mutated in ([duplicate, *rows], [*rows, duplicate]):
                with self.subTest(name=row['path'][-1], first=mutated[0] is duplicate):
                    with redirect_stdout(StringIO()) as refused:
                        with self.assertRaisesRegex(ValueError, 'expected exactly one catalog form'):
                            verify({'forms': mutated}, code, code)
                    self.assertEqual(refused.getvalue(), '')
            with redirect_stdout(StringIO()) as recovered:
                verify({'forms': list(reversed(rows))}, code, code)
            self.assertEqual(recovered.getvalue(), expected)

    def test_oracle_invalid_id_diagnostic_does_not_echo_nonprintable_path(self):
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
        for suffix in ('\n', '\r', '\0', '\x1b', '\u202e', '\u200b', '\u2028'):
            for index, form_id in ((0, 'invalid'), (len(rows), 'invalid'),
                                   (len(rows), rows[0]['id'])):
                with self.subTest(suffix=repr(suffix), form_id=form_id, index=index):
                    extra = {'path': ['A64', 'other' + suffix + 'name'], 'id': form_id}
                    catalog = {'forms': rows[:index] + [extra] + rows[index:]}
                    with redirect_stdout(StringIO()) as output:
                        with self.assertRaises(ValueError) as refused:
                            verify(catalog, code, code)
                    self.assertEqual(str(refused.exception),
                                     f'form {index}: missing, invalid or duplicate form ID')
                    self.assertEqual(output.getvalue(), '')
        with redirect_stdout(StringIO()) as output:
            verify({'forms': rows}, code, code)
        self.assertEqual(output.getvalue(), expected)


    def test_all_catalog_paths_have_a64_root_and_leaf(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        rows = [{'path': ['A64', 'group\U0001f680', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        rows.append({'path': ['A64', 'unselected'], 'id': 'a64:' + 'f' * 24})
        def run(catalog):
            output = StringIO()
            with redirect_stdout(output):
                verify({'forms': catalog}, code, code)
            return output.getvalue()
        expected = run(rows)
        for index, row in enumerate(rows):
            name = row['path'][-1]
            for path in ([name], ['A32', name], ['a64', name], ['other', 'A64', name]):
                with self.subTest(index=index, path=path):
                    changed = list(rows)
                    changed[index] = dict(row, path=path)
                    output = StringIO()
                    with redirect_stdout(output), self.assertRaisesRegex(ValueError, f'form {index}: invalid path'):
                        verify({'forms': changed}, code, code)
                    self.assertEqual(output.getvalue(), '')
                    self.assertEqual(run(rows), expected)
        for index in (0, 9, 10):
            changed = list(rows)
            changed[index] = dict(rows[index], path=['A64', '\ud800', rows[index]['path'][-1]])
            output = StringIO()
            with redirect_stdout(output), self.assertRaisesRegex(ValueError, f'form {index}: invalid path'):
                verify({'forms': changed}, code, code)
            self.assertEqual(output.getvalue(), '')
        self.assertEqual(run(rows), expected)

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

    def test_cli_rejects_malformed_utf8_bytes_in_catalog_strings(self):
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
        valid = json.dumps({'forms': rows, 'metadata': {'KEY_MARKER': 'VALUE_MARKER'}}).encode('ascii')
        malformed = (b'\x80', b'\xc0\xaf', b'\xe2\x82', b'\xed\xa0\x80',
                     b'\xf4\x90\x80\x80', b'\xff')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_bytes(content)
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, check=False)
            good = valid.replace(b'KEY_MARKER', 'é'.encode()).replace(b'VALUE_MARKER', '😀'.encode())
            expected = run(good)
            self.assertEqual(expected.returncode, 0, expected.stderr)
            self.assertEqual(len(expected.stdout.splitlines()), len(words))
            for marker in (b'KEY_MARKER', b'VALUE_MARKER'):
                for bad in malformed:
                    with self.subTest(marker=marker, bad=bad):
                        result = run(valid.replace(marker, bad))
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, b'')
                        self.assertIn(b'UnicodeDecodeError', result.stderr)
                        retry = run(good)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, expected.stdout)

    def test_oracle_cli_rejects_wrong_argument_counts(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        script = Path(__file__).with_name('check_a64_alu_catalog.py')
        def run(*args):
            return subprocess.run([sys.executable, str(script), *args],
                                  capture_output=True, text=True, check=False)
        usage = 'Usage: check_a64_alu_catalog.py --assembly | CATALOG EMITTED ASSEMBLED\n'
        for args in ((), ('x',), ('x', 'y'), ('x', 'y', 'z', 'extra'),
                     ('--assembly', 'extra'), ('--assembly', 'extra', 'extra'),
                     ('--assembly', 'x', 'y', 'z')):
            with self.subTest(args=args):
                result = run(*args)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, '')
                self.assertEqual(result.stderr, usage)
        assembly = run('--assembly')
        self.assertEqual(assembly.returncode, 0, assembly.stderr)
        self.assertEqual(assembly.stderr, '')
        self.assertEqual(assembly.stdout, '.text\n' + ''.join(line + '\n' for _, line in cases()))
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            catalog.write_text(json.dumps({'forms': rows}), encoding='utf-8')
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            verified = run(str(catalog), str(binary), str(binary))
            self.assertEqual(verified.returncode, 0, verified.stderr)
            self.assertEqual(verified.stderr, '')
            self.assertEqual(verified.stdout, ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                                                      for row, word in zip(rows, words)))

    def test_oracle_cli_reserves_assembly_flag_in_every_position(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from check_a64_alu_catalog import cases
        script = Path(__file__).with_name('check_a64_alu_catalog.py').resolve()
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        usage = 'Usage: check_a64_alu_catalog.py --assembly | CATALOG EMITTED ASSEMBLED\n'
        with TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'catalog.json').write_text(json.dumps({'forms': rows}), encoding='utf-8')
            data = b''.join(word.to_bytes(4, 'little') for word in words)
            for filename in ('code.bin', '--assembly'):
                (root / filename).write_bytes(data)
            def run(*args):
                return subprocess.run([sys.executable, str(script), *args],
                                      cwd=root, capture_output=True, text=True, check=False)
            for args in (('catalog.json', '--assembly', 'code.bin'),
                         ('catalog.json', 'code.bin', '--assembly'),
                         ('catalog.json', '--assembly', '--assembly')):
                with self.subTest(args=args):
                    result = run(*args)
                    self.assertEqual((result.returncode, result.stdout, result.stderr),
                                     (2, '', usage))
            for args in (('catalog.json', './--assembly', 'code.bin'),
                         ('catalog.json', 'code.bin', './--assembly'),
                         ('catalog.json', 'code.bin', 'code.bin')):
                with self.subTest(args=args):
                    result = run(*args)
                    self.assertEqual((result.returncode, result.stdout, result.stderr),
                                     (0, expected, ''))
            result = run('--assembly')
            self.assertEqual((result.returncode, result.stdout, result.stderr),
                             (0, '.text\n' + ''.join(line + '\n' for _, line in cases()), ''))

    def test_oracle_rejects_correlated_word_and_catalog_mutations(self):
        import contextlib
        import io
        from check_a64_alu_catalog import cases, verify
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        def encode(values):
            return b''.join(word.to_bytes(4, 'little') for word in values)
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        code = encode(words)
        for index, word in enumerate(words):
            for bit in range(32):
                with self.subTest(index=index, bit=bit):
                    bad = word ^ (1 << bit)
                    changed = encode(words[:index] + (bad,) + words[index+1:])
                    forms = rows[:index] + [dict(rows[index], fixed_bits={'mask': 0xffffffff, 'value': bad})] + rows[index+1:]
                    output = io.StringIO()
                    with contextlib.redirect_stdout(output):
                        with self.assertRaisesRegex(ValueError, 'unexpected fixed ALU fixture word'):
                            verify({'forms': forms}, changed, changed)
                    self.assertEqual(output.getvalue(), '')
        with contextlib.redirect_stdout(io.StringIO()) as output:
            verify({'forms': rows}, code, code)
        self.assertEqual(output.getvalue(), expected)

    def test_oracle_bounds_binary_reads(self):
        import json
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        import stat
        from types import SimpleNamespace
        from unittest.mock import MagicMock, patch
        from check_a64_alu_catalog import cases, read_fixture_bytes
        path = MagicMock()
        # Model a stable file larger than the bounded read, including its identity.
        metadata = SimpleNamespace(st_mode=stat.S_IFREG, st_dev=1, st_ino=2,
                                   st_size=1024, st_mtime_ns=3, st_ctime_ns=4)
        path.stat.return_value = metadata
        with patch('os.open', return_value=123), patch('os.fstat') as fstat, \
                patch('os.fdopen') as fdopen, patch('os.close') as close:
            fstat.return_value = metadata
            stream = fdopen.return_value.__enter__.return_value
            stream.read.return_value = b'x' * 41
            self.assertEqual(read_fixture_bytes(path), b'x' * 41)
            fdopen.assert_called_once_with(123, 'rb', closefd=False)
            stream.read.assert_called_once_with(41)
            fdopen.return_value.__exit__.assert_called_once()
            close.assert_called_once_with(123)
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        script = Path(__file__).with_name('check_a64_alu_catalog.py')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, good, bad = root / 'catalog.json', root / 'good.bin', root / 'bad.bin'
            catalog.write_text(json.dumps({'forms': rows}), encoding='utf-8')
            good.write_bytes(code)
            def run(emitted, assembled):
                return subprocess.run([sys.executable, str(script), str(catalog), str(emitted), str(assembled)],
                                      capture_output=True, text=True, check=False, timeout=10)
            for size in (0, 39, 41, 1024 * 1024):
                with bad.open('wb') as stream:
                    stream.write(code[:size])
                    stream.truncate(size)
                for emitted, assembled in ((bad, good), (good, bad), (bad, bad)):
                    with self.subTest(size=size, emitted=emitted.name, assembled=assembled.name):
                        result = run(emitted, assembled)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('emitter bytes differ', result.stderr)
                retry = run(good, good)
                self.assertEqual((retry.returncode, retry.stdout, retry.stderr), (0, expected, ''))

    def test_oracle_rejects_nonregular_binary_inputs(self):
        import json
        import os
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from check_a64_alu_catalog import cases, read_fixture_bytes
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        script = Path(__file__).with_name('check_a64_alu_catalog.py')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, good, fifo = root / 'catalog.json', root / 'good.bin', root / 'fifo'
            catalog.write_text(json.dumps({'forms': rows}), encoding='utf-8')
            good.write_bytes(code)
            invalid = [root]
            if hasattr(os, 'mkfifo') and hasattr(os, 'O_NONBLOCK'):
                os.mkfifo(fifo)
                invalid.append(fifo)
                real_open = os.open
                with patch('os.open', side_effect=lambda path, flags: real_open(fifo, flags)):
                    with self.assertRaisesRegex(ValueError, 'expected a regular ALU fixture file'):
                        read_fixture_bytes(good)
            def run(emitted, assembled):
                return subprocess.run([sys.executable, str(script), str(catalog), str(emitted), str(assembled)],
                                      capture_output=True, text=True, check=False, timeout=10)
            for bad in invalid:
                for emitted, assembled in ((bad, good), (good, bad), (bad, bad)):
                    with self.subTest(emitted=emitted, assembled=assembled):
                        result = run(emitted, assembled)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, '')
                        self.assertIn('expected a regular ALU fixture file', result.stderr)
                retry = run(good, good)
                self.assertEqual((retry.returncode, retry.stdout, retry.stderr), (0, expected, ''))

    def test_cli_rejects_escaped_lone_surrogates_before_evidence(self):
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
        valid = {'forms': rows, 'metadata': {'text': ['é', '😀']}}
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(code)
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(value):
                catalog.write_text(json.dumps(value), encoding='utf-8')
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, check=False)
            first = run(valid)
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertEqual(len(first.stdout.splitlines()), len(words))
            for bad in ('\ud800', '\udfff'):
                for index, value in enumerate((
                        {'forms': rows, bad: 'value'},
                        {'forms': rows, 'metadata': [bad]},
                        {'forms': rows, 'metadata': {bad: 1}},
                        {'forms': rows + [{'path': [bad, 'unselected'], 'id': 'a64:' + 'f'*24}]})):
                    with self.subTest(bad=repr(bad), position=index):
                        result = run(value)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(result.stdout, b'')
                        self.assertIn(b'invalid path' if index == 3 else b'invalid catalog Unicode string', result.stderr)
                        retry = run(valid)
                        self.assertEqual(retry.returncode, 0, retry.stderr)
                        self.assertEqual(retry.stdout, first.stdout)

    def test_oracle_rejects_nonregular_catalog_inputs(self):
        import json
        import os
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from check_a64_alu_catalog import cases, read_catalog_text
        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': 0xffffffff, 'value': word},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        expected = ''.join(f"{row['id']} {row['path'][-1]} {word:08x}\n"
                           for row, word in zip(rows, words))
        script = Path(__file__).with_name('check_a64_alu_catalog.py')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            catalog.write_text(json.dumps({'forms': rows, 'metadata': 'é😀'}, ensure_ascii=False),
                               encoding='utf-8')
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            invalid = [root]
            if hasattr(os, 'mkfifo') and hasattr(os, 'O_NONBLOCK'):
                fifo = root / 'fifo'
                os.mkfifo(fifo)
                link = root / 'link'
                link.symlink_to(fifo)
                invalid.extend([fifo, link])
                real_open = os.open
                with patch('os.open', side_effect=lambda path, flags: real_open(fifo, flags)), \
                        patch('os.close', wraps=os.close) as close:
                    with self.assertRaisesRegex(ValueError, 'expected a regular ALU catalog file'):
                        read_catalog_text(catalog)
                    close.assert_called_once()
                link.unlink()
                link.symlink_to(catalog)
                self.assertEqual(read_catalog_text(link), read_catalog_text(catalog))
                link.unlink()
                link.symlink_to(fifo)
            def run(path):
                return subprocess.run([sys.executable, str(script), str(path), str(binary), str(binary)],
                                      capture_output=True, text=True, check=False, timeout=5)
            for bad in invalid:
                with self.subTest(path=bad.name):
                    result = run(bad)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(result.stdout, '')
                    self.assertIn('expected a regular ALU catalog file', result.stderr)
                    retry = run(catalog)
                    self.assertEqual((retry.returncode, retry.stdout, retry.stderr), (0, expected, ''))

    def test_oracle_catalog_read_has_byte_limit(self):
        import os
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from check_a64_alu_catalog import read_catalog_text, MAX_CATALOG_BYTES
        with TemporaryDirectory() as directory:
            catalog = Path(directory) / 'catalog.json'
            # Use a small bound to test exact bytes, including multibyte UTF-8.
            with patch('check_a64_alu_catalog.MAX_CATALOG_BYTES', 16):
                for data in (b'', b'x' * 15, b'x' * 16, ('é' * 8).encode()):
                    catalog.write_bytes(data)
                    self.assertEqual(read_catalog_text(catalog), data.decode())
                for data in (b'x' * 17, ('é' * 9).encode()):
                    catalog.write_bytes(data)
                    with self.assertRaisesRegex(ValueError, 'ALU catalog exceeds byte limit'):
                        read_catalog_text(catalog)
                catalog.write_bytes(b'x' * 16)
                real_fstat = os.fstat

                def grow(fd):
                    snapshot = real_fstat(fd)
                    with catalog.open('ab') as stream:
                        stream.write(b'x')
                    return snapshot

                with patch('os.fstat', side_effect=grow):
                    with self.assertRaisesRegex(ValueError, 'ALU catalog exceeds byte limit'):
                        read_catalog_text(catalog)
                catalog.write_bytes(b'\xff')
                with self.assertRaises(UnicodeDecodeError):
                    read_catalog_text(catalog)
            with catalog.open('wb') as stream:
                stream.truncate(MAX_CATALOG_BYTES + 1)
            with self.assertRaisesRegex(ValueError, 'ALU catalog exceeds byte limit'):
                read_catalog_text(catalog)
            catalog.write_bytes(b'{}')
            self.assertEqual(read_catalog_text(catalog), '{}')

    def test_cli_input_errors_are_controlled_and_evidence_free(self):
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
        valid = json.dumps({'forms': rows}).encode('utf-8')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            args = [str(catalog), str(binary), str(binary)]
            def run(arguments):
                return subprocess.run([sys.executable, str(script), *arguments],
                                      capture_output=True, text=True, timeout=10, check=False)
            catalog.write_bytes(valid)
            good = run(args)
            self.assertEqual(good.returncode, 0, good.stderr)
            self.assertEqual(len(good.stdout.splitlines()), len(words))
            for content, diagnostic in ((b'{', 'JSONDecodeError'),
                                        (b'\xff', 'UnicodeDecodeError'),
                                        (b'null', 'invalid forms catalog'),
                                        (b'[' * 2000 + b']' * 2000, 'RecursionError|invalid forms catalog')):
                with self.subTest(diagnostic=diagnostic):
                    catalog.write_bytes(content)
                    refused = run(args)
                    self.assertEqual(refused.returncode, 1)
                    self.assertEqual(refused.stdout, '')
                    self.assertRegex(refused.stderr, diagnostic)
                    self.assertNotIn('Traceback', refused.stderr)
                    catalog.write_bytes(valid)
                    self.assertEqual(run(args).stdout, good.stdout)
            for index in range(3):
                missing = list(args)
                missing[index] = str(root / 'missing')
                refused = run(missing)
                self.assertEqual(refused.returncode, 1)
                self.assertEqual(refused.stdout, '')
                self.assertIn('FileNotFoundError', refused.stderr)
                self.assertNotIn('Traceback', refused.stderr)
            for invalid in ([], args[:1], args[:2], args + ['extra']):
                refused = run(invalid)
                self.assertEqual(refused.returncode, 2)
                self.assertEqual(refused.stdout, '')
                self.assertIn('Usage:', refused.stderr)
                self.assertNotIn('Traceback', refused.stderr)
            assembly = run(['--assembly'])
            self.assertEqual(assembly.returncode, 0, assembly.stderr)
            self.assertTrue(assembly.stdout.startswith('.text\n'))
            self.assertEqual(run(args).stdout, good.stdout)


    def test_oracle_catalog_refuses_changed_file(self):
        import os
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from check_a64_alu_catalog import read_catalog_text
        good, bad = '{"a":1}', '{"a":2}'
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, replacement = root / 'catalog.json', root / 'replacement.json'
            operations = ['swap', 'mutate', 'append', 'truncate']
            if os.name != 'nt':
                operations.append('replace_after_open')
            for operation in operations:
                with self.subTest(operation=operation):
                    catalog.write_text(good, encoding='utf-8')
                    replacement.write_text(bad, encoding='utf-8')
                    real_open, real_fstat = os.open, os.fstat
                    calls = 0

                    def open_replacement(path, flags):
                        return real_open(replacement, flags)

                    def change(fd):
                        nonlocal calls
                        snapshot = real_fstat(fd)
                        calls += 1
                        if calls == 1:
                            if operation == 'mutate':
                                catalog.write_text(bad, encoding='utf-8')
                                os.utime(catalog, ns=(1000000000, 1000000000))
                            elif operation == 'append':
                                with catalog.open('a', encoding='utf-8') as stream:
                                    stream.write(' ')
                            elif operation == 'truncate':
                                catalog.write_text('{}', encoding='utf-8')
                            elif operation == 'replace_after_open':
                                os.replace(replacement, catalog)
                        return snapshot

                    hook = (patch('os.open', side_effect=open_replacement) if operation == 'swap'
                            else patch('os.fstat', side_effect=change))
                    with hook, self.assertRaisesRegex(ValueError, 'ALU catalog changed during read'):
                        read_catalog_text(catalog)
                    catalog.write_text(good, encoding='utf-8')
                    self.assertEqual(read_catalog_text(catalog), good)
            if os.name != 'nt':
                link = root / 'link'
                link.symlink_to(catalog)
                self.assertEqual(read_catalog_text(link), good)
            for value in ('', 'é😀'):
                catalog.write_bytes(value.encode('utf-8'))
                self.assertEqual(read_catalog_text(catalog), value)


    def test_oracle_fixture_refuses_changed_file(self):
        import os
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from check_a64_alu_catalog import read_fixture_bytes
        good, bad = b'a' * 40, b'b' * 40
        with TemporaryDirectory() as directory:
            root = Path(directory)
            fixture, replacement = root / 'fixture.bin', root / 'replacement.bin'
            operations = ['swap', 'mutate', 'append', 'truncate']
            if os.name != 'nt':
                operations.append('replace_after_open')
            for operation in operations:
                with self.subTest(operation=operation):
                    fixture.write_bytes(good)
                    replacement.write_bytes(bad)
                    real_open, real_fstat = os.open, os.fstat
                    calls = 0

                    def open_replacement(path, flags):
                        return real_open(replacement, flags)

                    def change(fd):
                        nonlocal calls
                        snapshot = real_fstat(fd)
                        calls += 1
                        if calls == 1:
                            if operation == 'mutate':
                                fixture.write_bytes(bad)
                                os.utime(fixture, ns=(1000000000, 1000000000))
                            elif operation == 'append':
                                with fixture.open('ab') as stream:
                                    stream.write(b'x')
                            elif operation == 'truncate':
                                fixture.write_bytes(b'')
                            elif operation == 'replace_after_open':
                                os.replace(replacement, fixture)
                        return snapshot

                    hook = (patch('os.open', side_effect=open_replacement) if operation == 'swap'
                            else patch('os.fstat', side_effect=change))
                    with hook, self.assertRaisesRegex(ValueError, 'ALU fixture changed during read'):
                        read_fixture_bytes(fixture)
                    fixture.write_bytes(good)
                    self.assertEqual(read_fixture_bytes(fixture), good)
            for size in (0, 39, 40, 41, 42, 10000):
                data = b'x' * size
                fixture.write_bytes(data)
                self.assertEqual(read_fixture_bytes(fixture), data[:41])
            if os.name != 'nt':
                link = root / 'link'
                link.symlink_to(fixture)
                self.assertEqual(read_fixture_bytes(link), b'x' * 41)


    def test_oracle_requires_fixed_opcode_and_width_mask_bits(self):
        from contextlib import redirect_stdout
        from io import StringIO
        from check_a64_alu_catalog import cases, verify

        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        code = b''.join(word.to_bytes(4, 'little') for word in words)
        minimum = 0xff200000
        rows = [{'path': ['A64', name], 'id': f'a64:{word:024x}',
                 'fixed_bits': {'mask': minimum, 'value': word & minimum},
                 'target_state': 'unclassified'}
                for (name, _), word in zip(cases(), words)]
        def accepted(forms):
            output = StringIO()
            with redirect_stdout(output):
                verify({'forms': forms}, code, code)
            return output.getvalue()

        expected = accepted(rows)
        self.assertEqual(len(expected.splitlines()), 10)
        for index, word in enumerate(words):
            masks = [minimum & ~(1 << bit) for bit in range(32)
                     if minimum & (1 << bit)] + [1]
            for mask in masks:
                with self.subTest(index=index, mask=mask):
                    changed = rows[:index] + [
                        dict(rows[index], fixed_bits={'mask': mask, 'value': word & mask})
                    ] + rows[index + 1:]
                    output = StringIO()
                    with redirect_stdout(output), self.assertRaisesRegex(ValueError, 'fixed bits'):
                        verify({'forms': changed}, code, code)
                    self.assertEqual(output.getvalue(), '')
            self.assertEqual(accepted(rows), expected)
        full = [dict(row, fixed_bits={'mask': 0xffffffff, 'value': word})
                for row, word in zip(rows, words)]
        self.assertEqual(accepted(full), expected)


    def test_oracle_read_failures_close_descriptor_and_allow_retry(self):
        import errno
        import os
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from unittest.mock import patch, MagicMock
        from check_a64_alu_catalog import read_catalog_text, read_fixture_bytes
        with TemporaryDirectory() as directory:
            path = Path(directory) / 'input'
            for reader, data, expected in (
                (read_catalog_text, b'{"a":1}', '{"a":1}'),
                (read_fixture_bytes, b'x' * 40, b'x' * 40),
            ):
                path.write_bytes(data)
                for failure in ('fdopen', 'read', 'short'):
                    with self.subTest(reader=reader.__name__, failure=failure):
                        stream = MagicMock()
                        stream.__enter__.return_value = stream
                        injected = OSError(errno.EIO, 'injected read failure')
                        if failure == 'read':
                            stream.read.side_effect = injected
                        else:
                            stream.read.return_value = data[:-1]
                        real_open, real_close = os.open, os.close
                        with patch('os.open', wraps=real_open) as opened, \
                             patch('os.close', wraps=real_close) as closed, \
                             patch('os.fdopen', return_value=stream,
                                   side_effect=injected if failure == 'fdopen' else None):
                            if failure == 'short':
                                with self.assertRaisesRegex(ValueError, 'changed during read'):
                                    reader(path)
                            else:
                                with self.assertRaises(OSError) as caught:
                                    reader(path)
                                self.assertEqual(caught.exception.errno, errno.EIO)
                            opened.assert_called_once()
                            closed.assert_called_once()
                            fd = closed.call_args.args[0]
                            with self.assertRaises(OSError) as caught:
                                os.fstat(fd)
                            self.assertEqual(caught.exception.errno, errno.EBADF)
                        self.assertEqual(path.read_bytes(), data)
                        self.assertEqual(reader(path), expected)

    def test_cli_bounds_duplicate_member_diagnostic(self):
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
        valid = json.dumps({'forms': rows})
        with TemporaryDirectory() as directory:
            root = Path(directory)
            catalog, binary = root / 'catalog.json', root / 'code.bin'
            binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(content):
                catalog.write_text(content, encoding='utf-8')
                return subprocess.run([sys.executable, str(script), str(catalog), str(binary), str(binary)],
                                      capture_output=True, check=False)
            first = run(valid)
            self.assertEqual(first.returncode, 0, first.stderr)
            for key in ('x' * 100_000, '\x00' * 100_000, 'é' * 100_000, '🚀' * 100_000):
                with self.subTest(character=key[0]):
                    encoded = json.dumps(key)
                    malformed = valid[:-1] + ', ' + encoded + ': 0, ' + encoded + ': 1}'
                    result = run(malformed)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(result.stdout, b'')
                    self.assertIn(b'duplicate catalog JSON member:', result.stderr)
                    self.assertIn(b'100000 characters', result.stderr)
                    self.assertLess(len(result.stderr), 4096)
                    retry = run(valid)
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stdout, first.stdout)
            short = run(valid[:-1] + ', "id": 0, "id": 1}')
            self.assertNotEqual(short.returncode, 0)
            self.assertEqual(short.stdout, b'')
            self.assertIn(b"duplicate catalog JSON member: 'id'", short.stderr)

    def test_oracle_bounds_invalid_form_id_diagnostics(self):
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
        def run(extra=None):
            output = StringIO()
            with redirect_stdout(output):
                verify({'forms': rows + ([] if extra is None else [extra])}, code, code)
            return output.getvalue()
        expected = run()
        for char in ('x', 'é', '界', '🚀'):
            for kind in ('missing', 'invalid', 'duplicate'):
                with self.subTest(character=char, kind=kind):
                    row = {'path': ['A64', char * 100_000]}
                    if kind != 'missing':
                        row['id'] = 'invalid' if kind == 'invalid' else rows[0]['id']
                    output = StringIO()
                    with redirect_stdout(output), self.assertRaises(ValueError) as caught:
                        verify({'forms': rows + [row]}, code, code)
                    self.assertEqual(output.getvalue(), '')
                    self.assertEqual(str(caught.exception), 'form 10: missing, invalid or duplicate form ID')
                    self.assertLess(len(str(caught.exception).encode('utf-8')), 4096)
                    self.assertEqual(run(), expected)
        for name, label in (('x' * 64, 'x' * 64), ('x' * 65, 'form 10'),
                            ('a\n', 'form 10'), ('unknown_form', 'unknown_form')):
            with self.subTest(length=len(name)), self.assertRaises(ValueError) as caught:
                run({'path': ['A64', name]})
            self.assertEqual(str(caught.exception), label + ': missing, invalid or duplicate form ID')
        self.assertEqual(run({'path': ['A64', 'x' * 100_000], 'id': 'a64:' + 'f' * 24}), expected)

    def test_oracle_catalog_read_request_tracks_observed_size(self):
        import stat
        from types import SimpleNamespace
        from unittest.mock import MagicMock, patch
        from check_a64_alu_catalog import read_catalog_text
        for data in (b'', b'{}', 'é😀'.encode('utf-8'), b'x' * 4096):
            with self.subTest(size=len(data)):
                path = MagicMock()
                snapshot = SimpleNamespace(st_mode=stat.S_IFREG, st_dev=1, st_ino=2,
                                           st_size=len(data), st_mtime_ns=3, st_ctime_ns=4)
                path.stat.return_value = snapshot
                with patch('os.open', return_value=123), patch('os.fstat', return_value=snapshot), \
                        patch('os.fdopen') as fdopen, patch('os.close') as close:
                    stream = fdopen.return_value.__enter__.return_value
                    stream.read.return_value = data
                    self.assertEqual(read_catalog_text(path), data.decode('utf-8'))
                    stream.read.assert_called_once_with(len(data) + 1)
                    fdopen.return_value.__exit__.assert_called_once()
                    close.assert_called_once_with(123)

    def test_oracle_wide_catalog_preserves_global_validation_and_fixture_uniqueness(self):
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
        def run(forms):
            output = StringIO()
            with redirect_stdout(output):
                verify({'forms': forms}, code, code)
            return output.getvalue()
        expected = run(rows)
        extras = [{'path': ['A64', f'extra_{i // 2}'], 'id': f'a64:{i:024x}'}
                  for i in range(2048)]
        self.assertEqual(run(rows + extras), expected)
        selected = dict(rows[0], id='a64:' + 'f' * 24)
        for forms, diagnostic in (
                (rows + extras + [selected], 'expected exactly one catalog form'),
                (rows + extras + [extras[0]], 'duplicate form ID'),
                (rows + extras + [dict(selected, path=['A64', 'extra'], id='bad')], 'invalid or duplicate form ID'),
                (rows[1:] + extras, 'expected exactly one catalog form')):
            output = StringIO()
            with redirect_stdout(output), self.assertRaisesRegex(ValueError, diagnostic):
                verify({'forms': forms}, code, code)
            self.assertEqual(output.getvalue(), '')
            self.assertEqual(run(rows + extras), expected)

    def test_oracle_unicode_walk_uses_depth_not_width(self):
        import tracemalloc
        from check_a64_alu_catalog import require_unicode_scalars
        good = [{'meta': ['é', '😀', 1, None, True]}] * 100_000
        # Measure only traversal allocations, not the catalog itself.
        if tracemalloc.is_tracing():
            require_unicode_scalars(good)
        else:
            tracemalloc.start()
            try:
                require_unicode_scalars(good)
                peak = tracemalloc.get_traced_memory()[1]
            finally:
                tracemalloc.stop()
            self.assertLess(peak, 256 * 1024)
        for bad in ('\ud800', {'\udfff': 1}, {'key': ['\ud800']}, {'key': {'\udfff': 'ok'}}):
            with self.subTest(bad=repr(bad)):
                with self.assertRaisesRegex(ValueError, 'invalid catalog Unicode string'):
                    require_unicode_scalars({'forms': good[:1], 'metadata': bad})
                require_unicode_scalars(good[:1])
        deep = 'ok'
        for _ in range(2000):
            deep = [deep]
        require_unicode_scalars(deep)

    def test_imported_alu_catalog_round_trip_preserves_evidence(self):
        import copy
        import subprocess
        import sys
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from tools.isa.import_a64 import canonical
        from check_a64_alu_catalog import cases

        words = (0x0b020023, 0x4b020023, 0x0a020023, 0x2a020023, 0x4a020023,
                 0x8b020023, 0xcb020023, 0x8a020023, 0xaa020023, 0xca020023)
        names = [name for name, _ in cases()]
        self.assertEqual(len(names), len(words))
        def encoding(start, bits):
            return {'width': 32, 'values': [
                {'range': {'start': start, 'width': len(bits)},
                 'value': {'value': "'" + bits + "'"},
                 'should_be_mask': {'value': "'" + '0' * len(bits) + "'"}}]}
        groups = []
        for name, word in zip(names, words):
            leaf = {'_type': 'Instruction.Instruction', 'name': name,
                    'encoding': encoding(21, '0'), 'operation_id': name}
            groups.append({'_type': 'Instruction.InstructionGroup', 'name': 'groupe-é-' + name,
                           'encoding': encoding(24, f'{word >> 24:08b}'), 'children': [leaf]})
        # An inherited condition affects profile eligibility, not the stable form ID.
        groups[-1]['condition'] = {'_type': 'AST.Function', 'name': 'IsFeatureImplemented',
                                   'arguments': [{'_type': 'AST.Identifier', 'value': 'FEAT_EXAMPLE'}]}
        doc = {'_type': 'Instruction.Instructions', 'instructions': [
            {'_type': 'Instruction.InstructionSet', 'name': 'A64', 'read_width': 32,
             'children': groups}]}
        catalog = inventory(doc, {})
        self.assertEqual(catalog['entry_count'], len(words))
        by_name = {row['path'][-1]: row for row in catalog['forms']}
        for name, word in zip(names, words):
            self.assertEqual(by_name[name]['fixed_bits'],
                             {'mask': 0xff200000, 'value': word & 0xff200000})
        expected = ''.join(f"{by_name[name]['id']} {name} {word:08x}\n"
                           for name, word in zip(names, words)).encode('ascii')
        with TemporaryDirectory() as directory:
            root = Path(directory)
            path, emitted, assembled = root / 'catalog.json', root / 'emitted.bin', root / 'assembled.bin'
            for binary in (emitted, assembled):
                binary.write_bytes(b''.join(word.to_bytes(4, 'little') for word in words))
            script = Path(__file__).with_name('check_a64_alu_catalog.py')
            def run(value):
                path.write_bytes(canonical(value) + b'\n')
                return subprocess.run([sys.executable, str(script), str(path), str(emitted), str(assembled)],
                                      capture_output=True, timeout=10, check=False)
            def accepted(value):
                result = run(value)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, expected)
                self.assertEqual(result.stderr, b'')
            accepted(catalog)
            accepted(dict(catalog, forms=list(reversed(catalog['forms']))))
            excluded = inventory(doc, {'capability_policy': {'excluded': ['EXAMPLE']}})
            excluded_row = next(row for row in excluded['forms'] if row['path'][-1] == names[-1])
            self.assertEqual(excluded_row['id'], by_name[names[-1]]['id'])
            self.assertEqual(excluded_row['target_state'], 'excluded')
            ambiguous_doc = copy.deepcopy(doc)
            duplicate = copy.deepcopy(groups[-1])
            duplicate['name'] += '-alternative'
            ambiguous_doc['instructions'][0]['children'].append(duplicate)
            ambiguous = inventory(ambiguous_doc, {})
            self.assertEqual(ambiguous['entry_count'], len(words) + 1)
            incomplete_doc = copy.deepcopy(doc)
            incomplete_doc['instructions'][0]['children'][-1]['children'][0]['encoding']['values'] = []
            for value, diagnostic in ((excluded, b'incompatible profile or fixed bits'),
                                      (ambiguous, b'expected exactly one catalog form'),
                                      (inventory(incomplete_doc, {}), b'incompatible profile or fixed bits')):
                with self.subTest(diagnostic=diagnostic):
                    result = run(value)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertEqual(result.stdout, b'')
                    self.assertIn(names[-1].encode('ascii'), result.stderr)
                    self.assertIn(diagnostic, result.stderr)
                    accepted(catalog)
