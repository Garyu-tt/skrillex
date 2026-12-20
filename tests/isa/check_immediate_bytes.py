# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare catalog immediate widths and wire order with GNU as in three modes."""
import json
import math
import re
from pathlib import Path
import subprocess
import sys
import tempfile


TOOL_TIMEOUT_SECONDS = 15


# Deliberately independent of xed_model: equal-width rules can have different
# meanings, and the assembler fixtures cover only a small catalog subset.
_DIRECT_READS = {
    "UIMM8()": (0, (8, 8, 8)), "UIMM8_1()": (1, (8, 8, 8)),
    "SIMM8()": (0, (8, 8, 8)), "SE_IMM8()": (0, (8, 8, 8)),
    "UIMM16()": (0, (16, 16, 16)), "UIMM32()": (0, (32, 32, 32)),
    "UIMMv()": (0, (16, 32, 64)), "SIMMz()": (0, (16, 32, 32)),
}


# Independent opcode anchors for the six assembler fixture identities.
# MOV uses a partial opcode plus the encoded register selector, not a
# literal byte in the XED source. The other fixtures use literal opcodes.
_FIXTURE_OPCODE_PREFIXES = {
    "xed:ddb3af822c76b8b42791b6e0": (("0XC8",),),
    "xed:f2dfcdd356a9c8ae6853a054": (("0X6A",),),
    "xed:3eca9bc104bb2460c15e4586": (("0X05",),),
    "xed:ebf56a9239ada55dd87525e9": (("0B1011_1", "SRM[RRR]"),),
    "xed:42e563b4bc23173c0de8b984": (("0X0F", "0X78"), ("0X0F", "0X79")),
    "xed:09604643ad8f89f0062cf2df": (("0X0F", "0X78"), ("0X0F", "0X79")),
}


def validate_pattern_sources(forms):
    """Bind normalized alternatives to the retained source PATTERN fields."""
    if not isinstance(forms, list):
        raise ValueError("catalog forms must be a list")
    for index, form in enumerate(forms):
        if not isinstance(form, dict):
            raise ValueError(f"form {index}: invalid catalog record")
        identity = form.get("id", index)
        fields = form.get("fields")
        patterns = form.get("patterns")
        if not isinstance(fields, dict) or not isinstance(patterns, list):
            raise ValueError(f"{identity}: invalid source pattern containers")
        source = fields.get("PATTERN", [])
        if (not isinstance(source, list)
                or any(not isinstance(raw, str) for raw in source)
                or len(patterns) != len(source)):
            raise ValueError(f"{identity}: source pattern count or shape mismatch")
        for alternative, (raw, pattern) in enumerate(zip(source, patterns)):
            tokens = raw.split()
            literals = [token.upper() for token in tokens
                        if re.fullmatch(r"0x[0-9A-Fa-f]{2}", token)]
            if (not isinstance(pattern, dict) or pattern.get("raw") != raw
                    or pattern.get("tokens") != tokens
                    or pattern.get("literal_bytes") != literals):
                raise ValueError(f"{identity} alternative {alternative}: source pattern mismatch")
        if identity in _FIXTURE_OPCODE_PREFIXES:
            expected = _FIXTURE_OPCODE_PREFIXES[identity]
            width = len(expected[0])
            actual = [tuple(token.upper() for token in raw.split()[:width])
                      for raw in source]
            if sorted(actual) != sorted(expected):
                raise ValueError(f"{identity}: fixture opcode source mismatch")
            # Pin rule identity, not just width: a signed and unsigned read
            # can produce identical bytes for the assembler's sample values.
            expected_reads = {
                "xed:ddb3af822c76b8b42791b6e0": ("UIMM16()", "UIMM8_1()"),
                "xed:f2dfcdd356a9c8ae6853a054": ("SIMM8()",),
                "xed:3eca9bc104bb2460c15e4586": ("SIMMz()",),
                "xed:ebf56a9239ada55dd87525e9": ("UIMMv()",),
                "xed:42e563b4bc23173c0de8b984": ("UIMM8()", "UIMM8_1()"),
                "xed:09604643ad8f89f0062cf2df": ("UIMM8()", "UIMM8_1()"),
            }[identity]
            for prefix, raw in zip(actual, source):
                wanted = () if prefix == ("0X0F", "0X79") else expected_reads
                observed = tuple(token for token in raw.split() if token in _DIRECT_READS)
                if observed != wanted:
                    raise ValueError(f"{identity}: fixture immediate source mismatch")



def validate_read_provenance(forms):
    """Check source-rule identity and exact layouts of every encoding alternative."""
    for form in forms:
        for index, pattern in enumerate(form["patterns"]):
            expected = [token for token in pattern["raw"].split() if token in _DIRECT_READS]
            reads = pattern["explicit_immediate_reads"]
            if (not isinstance(reads, list)
                    or any(not isinstance(read, dict) for read in reads)
                    or [read.get("rule") for read in reads] != expected):
                raise ValueError(f"{form['id']} alternative {index}: wrong immediate source rules")
            for rule, read in zip(expected, reads):
                slot, sizes = _DIRECT_READS[rule]
                widths = read.get("bits_by_operand_size")
                expected_widths = dict(zip(("16", "32", "64"), sizes))
                if (type(read.get("slot")) is not int or read["slot"] != slot
                        or not isinstance(widths, dict)
                        or any(type(width) is not int for width in widths.values())
                        or widths != expected_widths):
                    raise ValueError(f"{form['id']} alternative {index}: wrong immediate layout for {rule}")


def encode_immediate(value, read, bits):
    widths = read.get("bits_by_operand_size")
    if not isinstance(widths, dict) or set(widths) != {"16", "32", "64"}:
        raise ValueError("invalid encoded immediate width map")
    for width in widths.values():
        if type(width) is not int or width not in (8, 16, 32, 64):
            raise ValueError(f"invalid encoded immediate width: {width!r}")
    width = widths[str(bits)]
    return value.to_bytes(width // 8, "little", signed=value < 0)


def verify(forms):
    by_id = {}
    for form in forms:
        identity = form["id"]
        if identity in by_id:
            raise ValueError("duplicate catalog form ID")
        by_id[identity] = form
    # Non-SSE4a fixtures each represent exactly one alternative. Do not let
    # opcode selection silently discard unexpected alternatives in these forms.
    for identity in ("xed:ddb3af822c76b8b42791b6e0", "xed:f2dfcdd356a9c8ae6853a054",
                     "xed:3eca9bc104bb2460c15e4586", "xed:ebf56a9239ada55dd87525e9"):
        patterns = by_id[identity]["patterns"]
        if (not isinstance(patterns, list) or len(patterns) != 1
                or not isinstance(patterns[0], dict)):
            raise ValueError(f"{identity}: expected exactly one immediate alternative")
    # These two forms contain exactly the immediate and register alternatives.
    # Validate the catalog shape before selecting either opcode for assembly.
    for identity in ("xed:42e563b4bc23173c0de8b984", "xed:09604643ad8f89f0062cf2df"):
        patterns = by_id[identity]["patterns"]
        if not isinstance(patterns, list) or len(patterns) != 2:
            raise ValueError(f"{identity}: invalid SSE4a alternatives")
        opcodes = []
        for pattern in patterns:
            literals = pattern.get("literal_bytes") if isinstance(pattern, dict) else None
            if not isinstance(literals, list) or any(not isinstance(token, str) for token in literals):
                raise ValueError(f"{identity}: invalid SSE4a alternatives")
            matches = [token for token in literals if token in ("0X78", "0X79")]
            if len(matches) != 1:
                raise ValueError(f"{identity}: invalid SSE4a alternatives")
            opcodes.extend(matches)
        if sorted(opcodes) != ["0X78", "0X79"]:
            raise ValueError(f"{identity}: invalid SSE4a alternatives")
    for identity in ("xed:ddb3af822c76b8b42791b6e0", "xed:f2dfcdd356a9c8ae6853a054",
                     "xed:3eca9bc104bb2460c15e4586", "xed:ebf56a9239ada55dd87525e9",
                     "xed:42e563b4bc23173c0de8b984", "xed:09604643ad8f89f0062cf2df"):
        for pattern in by_id[identity]["patterns"]:
            reads = pattern.get("explicit_immediate_reads")
            if not isinstance(reads, list) or any(not isinstance(read, dict) for read in reads):
                raise ValueError(f"{identity}: invalid immediate read records")
    validate_read_provenance(forms)
    # Instruction head bytes and source immediates are independent of the
    # importer. Values exercise the high bytes so padding cannot hide a mismatch.
    prepared = []
    for mode in (16, 32, 64):
        cases = [("xed:ddb3af822c76b8b42791b6e0", "enter $0x1234,$0x17",
                  mode, "c8", [0x1234, 0x17]),
                 ("xed:f2dfcdd356a9c8ae6853a054", "push $-7",
                  mode, "6a", [-7])]
        # Both fields contain high bits; retain the original low-bit controls.
        cases.append(("xed:ddb3af822c76b8b42791b6e0", "enter $0xfedc,$0xe7",
                      mode, "c8", [0xfedc, 0xe7]))
        if mode in (32, 64):
            # GNU AT&T immediate order is reversed relative to wire order.
            cases.extend([
                ("xed:42e563b4bc23173c0de8b984", "extrq $3,$7,%xmm1",
                 mode, "660f78c1", [7, 3]),
                ("xed:09604643ad8f89f0062cf2df", "insertq $3,$7,%xmm1,%xmm2",
                 mode, "f20f78d1", [7, 3]),
                ("xed:42e563b4bc23173c0de8b984", "extrq $0xe3,$0x97,%xmm1",
                 mode, "660f78c1", [0x97, 0xe3]),
                ("xed:09604643ad8f89f0062cf2df", "insertq $0xe3,$0x97,%xmm1,%xmm2",
                 mode, "f20f78d1", [0x97, 0xe3]),
                ("xed:42e563b4bc23173c0de8b984", "extrq %xmm1,%xmm2",
                 mode, "660f79d1", []),
                ("xed:09604643ad8f89f0062cf2df", "insertq %xmm1,%xmm2",
                 mode, "f20f79d1", []),
            ])
        for bits, reg in ((16, "ax"), (32, "eax"), (64, "rax")):
            if bits == 64 and mode != 64:
                continue
            prefix = "48" if bits == 64 else ("66" if (mode == 16) != (bits == 16) else "")
            value = 0x2345 if bits == 16 else 0x12345678
            cases.append(("xed:3eca9bc104bb2460c15e4586", f"add ${value},%{reg}",
                          bits, prefix + "05", [value]))
            # Negative boundary values must select the accumulator-wide
            # immediate, rather than the short sign-extended imm8 form.
            # For a 64-bit destination the wire payload is still 32 bits.
            for negative in (-129, -(1 << (min(bits, 32) - 1))):
                cases.append(("xed:3eca9bc104bb2460c15e4586", f"add ${negative},%{reg}",
                              bits, prefix + "05", [negative]))
            if bits == 64:
                value = 0x123456789abcdef0
            cases.append(("xed:ebf56a9239ada55dd87525e9", f"mov ${value},%{reg}",
                          bits, prefix + "b8", [value]))
            # Exercise a set high bit in every encoded immediate width:
            # negative ADD uses a sign-extended imm32 in 64-bit mode,
            # while MOV with a high unsigned bit needs the full width.
            negative = -0x2345 if bits == 16 else -0x12345678
            high = {16: 0xfedc, 32: 0xfedcba98, 64: 0xfedcba9876543210}[bits]
            cases.append(("xed:3eca9bc104bb2460c15e4586", f"add ${negative},%{reg}",
                          bits, prefix + "05", [negative]))
            cases.append(("xed:ebf56a9239ada55dd87525e9", f"mov ${high},%{reg}",
                          bits, prefix + "b8", [high]))
        for identity, asm, bits, head, values in cases:
            patterns = by_id[identity]["patterns"]
            if len(patterns) > 1:
                # EXTRQ and INSERTQ each group 0F 78 and 0F 79 under one ID.
                opcode = "0X" + head[4:6].upper()
                patterns = [p for p in patterns if opcode in p["literal_bytes"]]
            pattern, = patterns
            reads = pattern["explicit_immediate_reads"]
            slots = [r.get("slot") for r in reads]
            if (any(type(slot) is not int for slot in slots)
                    or slots != list(range(len(values)))):
                raise ValueError(f"{asm}: wrong immediate slots")
            expected = bytes.fromhex(head) + b"".join(
                encode_immediate(value, r, bits)
                for r, value in zip(reads, values))
            # Both SSE4a immediate fields are fixed bytes, including the
            # operand-size key not exercised by the assembler fixtures.
            if len(by_id[identity]["patterns"]) == 2 and any(
                    r["bits_by_operand_size"] != {"16": 8, "32": 8, "64": 8}
                    for r in reads):
                raise ValueError(f"{asm}: invalid SSE4a immediate width map")
            prepared.append((mode, asm, identity, expected))
    with tempfile.TemporaryDirectory() as directory:
        obj, raw = (Path(directory) / name for name in ("fixture.o", "fixture.bin"))
        for mode, asm, identity, expected in prepared:
            obj.unlink(missing_ok=True)
            raw.unlink(missing_ok=True)
            subprocess.run(["as", "--64", "-o", obj, "-"], check=True, text=True,
                           input=f".text\n.code{mode}\n{asm}\n", timeout=TOOL_TIMEOUT_SECONDS)
            if obj.is_symlink():
                raise ValueError(f".code{mode} {asm}: as produced a symbolic link")
            if not obj.is_file():
                raise ValueError(f".code{mode} {asm}: as produced no output")
            if obj.stat().st_nlink != 1:
                raise ValueError(f".code{mode} {asm}: as produced a hard-linked output")
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True,
                           timeout=TOOL_TIMEOUT_SECONDS)
            if raw.is_symlink():
                raise ValueError(f".code{mode} {asm}: objcopy produced a symbolic link")
            if not raw.is_file():
                raise ValueError(f".code{mode} {asm}: objcopy produced no output")
            if raw.stat().st_nlink != 1:
                raise ValueError(f".code{mode} {asm}: objcopy produced a hard-linked output")
            with raw.open("rb") as stream:
                actual = stream.read(len(expected) + 1)
            if expected != actual:
                extra = " (extra bytes)" if len(actual) > len(expected) else ""
                raise ValueError(f".code{mode} {asm}: catalog expects {expected.hex()}, "
                                 f"assembler produced {actual.hex()}{extra}")
    # Publish successful comparisons only after every tool and cleanup succeeds.
    for mode, asm, identity, expected in prepared:
        print(mode, asm, identity, expected.hex())


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON member: {key!r}")
        result[key] = value
    return result


def _reject_constant(value):
    raise ValueError(f"invalid JSON constant: {value}")


def _finite_float(value):
    number = float(value)
    if not math.isfinite(number):
        raise ValueError(f"non-finite JSON number: {value}")
    return number


def load_catalog(path):
    """Reject ambiguous source evidence before verifying any instruction bytes."""
    return json.loads(Path(path).read_bytes(), object_pairs_hook=_unique_object,
                      parse_constant=_reject_constant, parse_float=_finite_float)


if __name__ == "__main__":
    forms = load_catalog(sys.argv[1])["forms"]
    validate_pattern_sources(forms)
    verify(forms)
