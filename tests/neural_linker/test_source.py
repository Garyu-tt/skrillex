# SPDX-License-Identifier: GPL-3.0-or-later
from copy import deepcopy
import os
from pathlib import Path
import struct
import subprocess
import unittest

from tools.superopt.bitwise import GRAPH_FORMAT, RewriteError, parse_graph

from tools.neural_linker.source import (
    SourceCertificateError,
    _decode_result,
    probe_x64_source,
    validate_x64_certificate,
    validate_x64_deferred,
)


ROOT = Path(__file__).resolve().parents[2]
CERTIFIER = Path(os.environ.get(
    "SKR_NEURAL_SOURCE_CERTIFIER",
    str(ROOT / "build" / "neural-source-certify"),
))
ABSORPTION = bytes.fromhex("4889f84821f04809f84821f0")


def certifier_executable() -> Path:
    candidates = ([CERTIFIER.with_suffix(".exe"), CERTIFIER]
                  if os.name == "nt" and not CERTIFIER.suffix else [CERTIFIER])
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise AssertionError(f"source certifier is missing: {CERTIFIER}")


class SourceBoundaryTests(unittest.TestCase):
    def test_lift_stop_byte_offset_is_not_a_usir_instruction_index(self):
        source = bytes.fromhex("48c7c005000000") * 10 + bytes.fromhex("0f0b")
        result = probe_x64_source(source, 0x1000, CERTIFIER)
        self.assertEqual(result["status"], "deferred")
        self.assertEqual(result["reason"], "partial-input")
        self.assertEqual(result["bytes_consumed"], 70)
        self.assertEqual(result["stop_offset"], 70)
        self.assertIsNone(result["failing_usir_instruction"])

    def test_zero_input_slice_is_machine_readable_deferred_work(self):
        source = bytes.fromhex("48c7c0000000004883e000")
        result = probe_x64_source(source, 0x2000, CERTIFIER)
        self.assertEqual(result["status"], "deferred")
        self.assertEqual(result["reason"], "no-inputs")
        self.assertEqual(result["stop_offset"], len(source))
        self.assertIsInstance(result["failing_usir_instruction"], int)

    def test_certificate_integer_identity_fields_reject_nonintegers(self):
        guest_pc = 0x1000
        valid = probe_x64_source(ABSORPTION, guest_pc, CERTIFIER)
        self.assertEqual(valid["status"], "certified")
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)
        for field in ("abi_version", "source_byte_count", "guest_pc",
                      "next_pc", "width"):
            value = valid["certificate"][field]
            for invalid in (float(value), str(value), None, True, False):
                with self.subTest(field=field, invalid=invalid):
                    changed = deepcopy(valid)
                    changed["certificate"][field] = invalid
                    with self.assertRaises(SourceCertificateError):
                        validate_x64_certificate(changed, ABSORPTION, guest_pc)
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)

    def test_source_json_integer_conversion_is_bounded(self):
        for digits in (21, 100, 4301, 10000):
            for sign in (b"", b"-"):
                with self.subTest(digits=digits, sign=sign):
                    data = b'{"value":' + sign + b"9" * digits + b"}"
                    with self.assertRaisesRegex(
                            SourceCertificateError, "integer exceeds 20 digits"):
                        _decode_result(data)
        for token in (b"0", b"1", b"-1", b"18446744073709551615",
                      b"-18446744073709551615"):
            with self.subTest(token=token):
                self.assertEqual(
                    _decode_result(b'{"value":' + token + b"}"),
                    {"value": int(token)})

    def test_source_json_rejects_floating_point_tokens(self):
        for token in (b"0.0", b"-0.0", b"1.5", b"1e0", b"1E+1",
                      b"1e9999", b"-1e9999", b"1e-9999",
                      b"0." + b"9" * 10000):
            for data in (b'{"value":' + token + b'}',
                         b'{"nested":[{"value":' + token + b'}]}'):
                with self.subTest(token=token[:40], nested=data.startswith(b'{"nested"')):
                    with self.assertRaisesRegex(
                            SourceCertificateError, "floating-point number"):
                        _decode_result(data)
        for data, expected in (
                (b'{"value":0}', {"value": 0}),
                (b'{"value":18446744073709551615}', {"value": (1 << 64) - 1}),
                (b'{"value":-1}', {"value": -1}),
                (b'{"value":"1e9999"}', {"value": "1e9999"}),
                (b'{"nested":[0,1,null]}', {"nested": [0, 1, None]})):
            with self.subTest(data=data):
                self.assertEqual(_decode_result(data), expected)

    def test_direct_certificate_validation_checks_source_input(self):
        guest_pc = 0x1000
        valid = probe_x64_source(ABSORPTION, guest_pc, CERTIFIER)
        self.assertEqual(valid["status"], "certified")
        for invalid in (bytearray(ABSORPTION), memoryview(ABSORPTION),
                        "bytes", None, b"", b"x" * 961, False, 1):
            with self.subTest(source_type=type(invalid)):
                with self.assertRaisesRegex(SourceCertificateError,
                                            "bounded nonempty bytes"):
                    validate_x64_certificate(valid, invalid, guest_pc)
        for invalid in (float(guest_pc), True, False, str(guest_pc), None,
                        -1, (1 << 64) - 2, 1 << 64):
            with self.subTest(guest_pc=invalid):
                with self.assertRaisesRegex(SourceCertificateError,
                                            "64-bit range"):
                    validate_x64_certificate(valid, ABSORPTION, invalid)
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, guest_pc), valid)

    def test_source_input_requires_exact_builtin_bytes(self):
        class Plain(bytes):
            pass

        class LyingLength(bytes):
            def __len__(self):
                return 1

        class ThrowingLength(bytes):
            def __len__(self):
                raise AssertionError("source length hook invoked")

        class ThrowingConcat(bytes):
            def __radd__(self, other):
                raise AssertionError("source concatenation hook invoked")

        for invalid in (Plain(ABSORPTION), LyingLength(b""),
                        LyingLength(b"x" * 961), ThrowingLength(ABSORPTION),
                        ThrowingConcat(ABSORPTION)):
            with self.subTest(source_type=type(invalid)):
                with self.assertRaisesRegex(SourceCertificateError,
                                            "bounded nonempty bytes"):
                    probe_x64_source(invalid, 0x1000, CERTIFIER)
                with self.assertRaisesRegex(SourceCertificateError,
                                            "bounded nonempty bytes"):
                    validate_x64_certificate(None, invalid, 0x1000)
        valid = probe_x64_source(ABSORPTION, 0x1000, CERTIFIER)
        self.assertEqual(
            validate_x64_certificate(valid, ABSORPTION, 0x1000), valid)

    def test_direct_deferred_validation_checks_source_size(self):
        class IntSubclass(int):
            def __ge__(self, other):
                raise AssertionError("source size comparison invoked")

        raw = {"format": "skrillex.x64-neural-source-certificate.v1",
               "status": "deferred", "reason": "partial-input",
               "lift_status": "unsupported", "lift_end": 0,
               "bytes_consumed": 0, "needs_more": 0, "stop_offset": 0,
               "failing_usir_instruction": None}
        for size in (False, True, 0, -1, 961, 1 << 64, 1.0,
                     float("inf"), float("nan"), None, "1", IntSubclass(1)):
            with self.subTest(size=size):
                with self.assertRaisesRegex(
                        SourceCertificateError, "source size is outside"):
                    validate_x64_deferred(raw, size)
        for size in (1, 960):
            self.assertEqual(validate_x64_deferred(raw, size), raw)

    def test_graph_text_operands_require_exact_builtin_strings(self):
        class Plain(str):
            pass

        class Spoof:
            def __eq__(self, other):
                return True

        class Throw:
            def __eq__(self, other):
                raise AssertionError("graph operand comparison invoked")

        class ThrowString(str):
            def __eq__(self, other):
                raise AssertionError("graph operand comparison invoked")

        for op, value in (("INPUT", "x"), ("CONST", "zero"),
                          ("CONST", "ones")):
            def graph(operand):
                return {"format": GRAPH_FORMAT, "inputs": ["x"],
                        "nodes": [[op, operand]], "output": 0}

            for bad in (Plain(value), Spoof(), Throw(), ThrowString(value),
                        None, 1, True, [], {}):
                with self.subTest(op=op, value=value, operand_type=type(bad)):
                    with self.assertRaisesRegex(
                            RewriteError, "unsupported or malformed node 0"):
                        parse_graph(graph(bad))
            self.assertEqual(parse_graph(graph(value)).as_json(), graph(value))

    def test_graph_text_metadata_requires_exact_builtin_strings(self):
        class Plain(str):
            pass

        class Spoof:
            def __eq__(self, other):
                return True
            __ne__ = lambda self, other: False

        class Throw:
            def __eq__(self, other):
                raise AssertionError("graph metadata comparison invoked")
            __ne__ = __eq__

        class ThrowString(str):
            def __eq__(self, other):
                raise AssertionError("graph metadata comparison invoked")
            __ne__ = __eq__
            def __hash__(self):
                raise AssertionError("graph metadata hash invoked")

        for field, value, diagnostic in (
                ("format", GRAPH_FORMAT, "unknown graph format"),
                ("input", "x", "graph inputs must contain"),
                ("opcode", "INPUT", "node 0 must be an opcode")):
            def graph(candidate):
                return {"format": candidate if field == "format" else GRAPH_FORMAT,
                        "inputs": [candidate if field == "input" else "x"],
                        "nodes": [[candidate if field == "opcode" else "INPUT", "x"]],
                        "output": 0}

            for bad in (Plain(value), Spoof(), Throw(), ThrowString(value),
                        None, 1, True, [], {}):
                with self.subTest(field=field, operand_type=type(bad)):
                    with self.assertRaisesRegex(RewriteError, diagnostic):
                        parse_graph(graph(bad))
            self.assertEqual(parse_graph(graph(value)).as_json(), graph(value))

    def test_graph_containers_require_exact_builtin_types(self):
        class PlainDict(dict):
            pass
        class PlainList(list):
            pass
        class ThrowDict(dict):
            def __iter__(self):
                raise AssertionError("graph dictionary iteration invoked")
            def __getitem__(self, key):
                raise AssertionError("graph dictionary lookup invoked")
        class ThrowList(list):
            def __iter__(self):
                raise AssertionError("graph list iteration invoked")
            def __len__(self):
                raise AssertionError("graph list length invoked")
            def __getitem__(self, key):
                raise AssertionError("graph list lookup invoked")
        def graph():
            return {"format": GRAPH_FORMAT, "inputs": ["x"],
                    "nodes": [["INPUT", "x"]], "output": 0}
        for cls in (PlainDict, ThrowDict):
            with self.subTest(container=cls):
                with self.assertRaisesRegex(RewriteError, "graph must be a built-in dict"):
                    parse_graph(cls(graph()))
        for cls in (PlainList, ThrowList):
            for field, diagnostic in (("inputs", "graph inputs must contain"),
                                      ("nodes", "graph must contain"),
                                      ("node", "node 0 must be an opcode")):
                raw = graph()
                if field == "node":
                    raw["nodes"][0] = cls(raw["nodes"][0])
                else:
                    raw[field] = cls(raw[field])
                with self.subTest(container=cls, field=field):
                    with self.assertRaisesRegex(RewriteError, diagnostic):
                        parse_graph(raw)
        self.assertEqual(parse_graph(graph()).as_json(), graph())
        constant = {"format": GRAPH_FORMAT, "inputs": [],
                    "nodes": [["CONST", "zero"]], "output": 0}
        self.assertEqual(parse_graph(constant).as_json(), constant)
        # Index access and iteration must not disagree during snapshotting.
        class FlipList(list):
            reads = 0
            def __iter__(self):
                self.reads += 1
                return iter(["INPUT", "missing"])
        raw = graph()
        raw["nodes"][0] = FlipList(raw["nodes"][0])
        with self.assertRaisesRegex(RewriteError, "node 0 must be an opcode"):
            parse_graph(raw)
        self.assertEqual(raw["nodes"][0].reads, 0)

    def test_graph_keys_require_exact_strings(self):
        class PlainKey(str):
            pass
        class HookKey(str):
            calls = 0
            armed = False
            def __hash__(self):
                if self.armed:
                    type(self).calls += 1
                    raise AssertionError("graph key hash invoked")
                return str.__hash__(self)
            def __eq__(self, other):
                if self.armed:
                    type(self).calls += 1
                    raise AssertionError("graph key equality invoked")
                return str.__eq__(self, other)
        def graph():
            return {"format": GRAPH_FORMAT, "inputs": ["x"],
                    "nodes": [["INPUT", "x"]], "output": 0}
        for field in graph():
            for cls in (PlainKey, HookKey):
                raw = graph()
                value = raw.pop(field)
                key = cls(field)
                raw[key] = value
                if cls is HookKey:
                    key.armed = True
                    cls.calls = 0
                with self.subTest(field=field, key_type=cls):
                    with self.assertRaisesRegex(RewriteError, "graph keys must be built-in strings"):
                        parse_graph(raw)
                    if cls is HookKey:
                        self.assertEqual(cls.calls, 0)
        raw = graph()
        raw[1] = None
        with self.assertRaisesRegex(RewriteError, "graph keys must be built-in strings"):
            parse_graph(raw)
        self.assertEqual(parse_graph(graph()).as_json(), graph())

    def test_graph_index_and_size_boundaries(self):
        class HookInt(int):
            calls = 0
            def __le__(self, other):
                type(self).calls += 1
                raise AssertionError("index comparison invoked")
            __lt__ = __le__
            __ge__ = __le__
            __gt__ = __le__

        def graph():
            return {"format": GRAPH_FORMAT, "inputs": ["x", "y", "z"],
                    "nodes": [["INPUT", "x"], ["INPUT", "y"],
                              ["IXOR", 0, 1]], "output": 2}

        for op in ("IAND", "IOR", "IXOR"):
            for operand in (1, 2):
                for value in (False, True, 0.0, "0", -1, 2, 3,
                              1 << 64, HookInt(0)):
                    raw = graph()
                    raw["nodes"][2][0] = op
                    raw["nodes"][2][operand] = value
                    with self.subTest(op=op, operand=operand, value=value):
                        with self.assertRaisesRegex(RewriteError, "operand of node 2"):
                            parse_graph(raw)
                raw = graph()
                raw["nodes"][2][0] = op
                raw["nodes"][2][operand] = 1
                self.assertEqual(parse_graph(raw).as_json(), raw)
        for value in (False, True, 0.0, "0", -1, 3, 1 << 64, HookInt(0)):
            raw = graph()
            raw["output"] = value
            with self.subTest(output=value):
                with self.assertRaisesRegex(RewriteError, "graph output"):
                    parse_graph(raw)
        self.assertEqual(HookInt.calls, 0)
        for output in (0, 1, 2):
            raw = graph()
            raw["output"] = output
            self.assertEqual(parse_graph(raw).as_json(), raw)

        raw = graph()
        raw["nodes"] = [["INPUT", "x"]] + [["IXOR", i - 1, 0] for i in range(1, 64)]
        raw["output"] = 63
        self.assertEqual(parse_graph(raw).as_json(), raw)
        for nodes in ([], raw["nodes"] + [["IXOR", 63, 0]]):
            with self.subTest(node_count=len(nodes)):
                with self.assertRaisesRegex(RewriteError, "graph must contain 1 to 64 nodes"):
                    parse_graph({**raw, "nodes": nodes})
        with self.assertRaisesRegex(RewriteError, "at most three unique identifiers"):
            parse_graph({**raw, "inputs": ["x", "y", "z", "w"]})
        single = {**raw, "nodes": [["CONST", "zero"]], "inputs": [], "output": 0}
        self.assertEqual(parse_graph(single).as_json(), single)

    def test_next_pc_must_remain_representable(self):
        maximum = (1 << 64) - 1
        last_valid_pc = maximum - len(ABSORPTION)
        result = probe_x64_source(ABSORPTION, last_valid_pc, CERTIFIER)
        self.assertEqual(result["certificate"]["next_pc"], maximum)

        invalid_pc = last_valid_pc + 1
        with self.assertRaisesRegex(SourceCertificateError, "64-bit range"):
            probe_x64_source(ABSORPTION, invalid_pc, CERTIFIER)

        request = (b"SKRNSRC1" +
                   struct.pack("<QI", invalid_pc, len(ABSORPTION)) +
                   ABSORPTION)
        completed = subprocess.run(
            [str(certifier_executable())], input=request, capture_output=True,
            check=False,
        )
        self.assertEqual(completed.returncode, 1)
        self.assertEqual(completed.stdout, b"")
        self.assertEqual(completed.stderr, b"")


if __name__ == "__main__":
    unittest.main()
