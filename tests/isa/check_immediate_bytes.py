# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare catalog immediate widths and wire order with GNU as in three modes."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


TOOL_TIMEOUT_SECONDS = 15


def encode_immediate(value, read, bits, expected_widths=None):
    widths = read.get("bits_by_operand_size")
    if not isinstance(widths, dict) or set(widths) != {"16", "32", "64"}:
        raise ValueError("invalid encoded immediate width map")
    for width in widths.values():
        if type(width) is not int or width not in (8, 16, 32, 64):
            raise ValueError(f"invalid encoded immediate width: {width!r}")
    if expected_widths is not None and tuple(widths[key] for key in ("16", "32", "64")) != expected_widths:
        raise ValueError("incorrect immediate width map for fixture")
    width = widths[str(bits)]
    return value.to_bytes(width // 8, "little", signed=value < 0)


def verify(forms):
    by_id = {}
    for form in forms:
        identity = form.get("id") if isinstance(form, dict) else None
        if not isinstance(identity, str) or not identity.strip():
            raise ValueError("invalid catalog form ID")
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
    # Instruction head bytes and source immediates are independent of the
    # importer. Values exercise the high bytes so padding cannot hide a mismatch.
    # Independent expected maps, in effective operand-size order 16/32/64.
    fixture_widths = {
        "xed:ddb3af822c76b8b42791b6e0": ((16, 16, 16), (8, 8, 8)),
        "xed:f2dfcdd356a9c8ae6853a054": ((8, 8, 8),),
        "xed:3eca9bc104bb2460c15e4586": ((16, 32, 32),),
        "xed:ebf56a9239ada55dd87525e9": ((16, 32, 64),),
    }
    prepared = []
    for mode in (16, 32, 64):
        cases = [("xed:ddb3af822c76b8b42791b6e0", "enter $0x1234,$0x17",
                  mode, "c8", [0x1234, 0x17]),
                 ("xed:f2dfcdd356a9c8ae6853a054", "push $-7",
                  mode, "6a", [-7])]
        if mode in (32, 64):
            # GNU AT&T immediate order is reversed relative to wire order.
            cases.extend([
                ("xed:42e563b4bc23173c0de8b984", "extrq $3,$7,%xmm1",
                 mode, "660f78c1", [7, 3]),
                ("xed:09604643ad8f89f0062cf2df", "insertq $3,$7,%xmm1,%xmm2",
                 mode, "f20f78d1", [7, 3]),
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
            if bits == 64:
                value = 0x123456789abcdef0
            cases.append(("xed:ebf56a9239ada55dd87525e9", f"mov ${value},%{reg}",
                          bits, prefix + "b8", [value]))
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
                encode_immediate(value, r, bits, fixture_widths[identity][slot]
                                 if identity in fixture_widths else None)
                for slot, (r, value) in enumerate(zip(reads, values)))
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
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True,
                           timeout=TOOL_TIMEOUT_SECONDS)
            if raw.is_symlink():
                raise ValueError(f".code{mode} {asm}: objcopy produced a symbolic link")
            if not raw.is_file():
                raise ValueError(f".code{mode} {asm}: objcopy produced no output")
            with raw.open("rb") as stream:
                actual = stream.read(len(expected) + 1)
            if expected != actual:
                extra = " (extra bytes)" if len(actual) > len(expected) else ""
                raise ValueError(f".code{mode} {asm}: catalog expects {expected.hex()}, "
                                 f"assembler produced {actual.hex()}{extra}")
    # Publish successful comparisons only after every tool and cleanup succeeds.
    for mode, asm, identity, expected in prepared:
        print(mode, asm, identity, expected.hex())


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
