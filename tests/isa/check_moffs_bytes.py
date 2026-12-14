# SPDX-License-Identifier: GPL-3.0-or-later
"""Check every MOV moffs width/direction against actual GNU assembler output."""
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# Each small assembler comparison must have a finite tool budget.
TOOL_TIMEOUT_SECONDS = 10


def check_data_operands(form, opcode):
    store = opcode in (0xa2, 0xa3)
    byte_operand = opcode in (0xa0, 0xa2)
    memory = ("MEM0", "MEM0", "w" if store else "r", "b" if byte_operand else "v")
    accumulator = ("REG0", "XED_REG_AL" if byte_operand else "OrAX()",
                   "r" if store else "w", "IMPL")
    expected = (memory, accumulator) if store else (accumulator, memory)
    layouts = form.get("operands")
    if not isinstance(layouts, list) or not layouts:
        raise ValueError(f"{form['id']}: invalid moffs operand layouts")
    for layout in layouts:
        items = layout.get("items") if isinstance(layout, dict) else None
        if not isinstance(items, list) or any(
                not isinstance(item, dict) or not isinstance(item.get("slot"), str)
                or not item["slot"] for item in items):
            raise ValueError(f"{form['id']}: invalid moffs operand items")
        primary = [item for item in items if item["slot"] in ("MEM0", "REG0")]
        if len(primary) != 2 or any(
                (item["slot"], item.get("expression"), item.get("access")) != spec[:3]
                or item.get("qualifiers") != [spec[2], spec[3]]
                for item, spec in zip(primary, expected)):
            raise ValueError(f"{form['id']}: incorrect moffs data operands")


def verify(forms, *, address_boundaries=False):
    offsets = {}
    identities = set()
    for form in forms:
        identity = form["id"]
        if not isinstance(identity, str) or not identity.strip() or identity in identities:
            raise ValueError(f"invalid or duplicate form identity: {identity!r}")
        identities.add(identity)
        for pattern in form["patterns"]:
            widths = pattern["moffs_bits_by_address_size"]
            tokens = pattern["tokens"]
            if (not isinstance(tokens, list) or any(not isinstance(token, str) for token in tokens)
                    or tokens.count("MEMDISPv()") > 1):
                raise ValueError(f"{identity}: invalid pattern tokens")
            if ("MEMDISPv()" in tokens) != (widths is not None):
                raise ValueError(f"{form['id']}: moffs token/width mismatch")
            if widths is None:
                continue
            literals = pattern["literal_bytes"]
            if (not isinstance(literals, list) or len(literals) != 1
                    or not isinstance(literals[0], str)):
                raise ValueError(f"{identity}: invalid moffs literal bytes")
            # Check the derived opcode against the original pattern tokens.
            opcode_tokens = [token.upper() for token in tokens
                             if re.fullmatch(r"0x[0-9A-Fa-f]{2}", token)]
            if opcode_tokens != [literals[0].upper()]:
                raise ValueError(f"{identity}: moffs opcode token mismatch")
            opcode_index = next(i for i, token in enumerate(tokens)
                                if re.fullmatch(r"0x[0-9A-Fa-f]{2}", token))
            if opcode_index >= tokens.index("MEMDISPv()"):
                raise ValueError(f"{identity}: moffs opcode must precede offset")
            key = int(literals[0], 16)
            if form["iclass"] != "MOV" or key in offsets or pattern["explicit_immediate_reads"] != []:
                raise ValueError(f"unexpected moffs pattern {form['id']}")
            if (not isinstance(widths, dict) or set(widths) != {"16", "32", "64"}
                    or any(type(widths[k]) is not int or widths[k] != int(k) for k in widths)):
                raise ValueError(f"{form['id']}: invalid moffs address widths")
            check_data_operands(form, key)
            offsets[key] = (form["id"], widths)
    if set(offsets) != set(range(0xa0, 0xa4)):
        raise ValueError("expected MOV moffs opcodes A0 through A3")

    count = 0
    with tempfile.TemporaryDirectory() as temp:
        obj, raw = (Path(temp) / name for name in ("case.o", "case.bin"))
        cases = [{16: 0xa137, 32: 0x92345678, 64: 0x9182736455463728}]
        if address_boundaries:
            cases.extend(({width: 0 for width in (16, 32, 64)},
                          {width: 1 << (width - 1) for width in (16, 32, 64)},
                          {width: (1 << width) - 1 for width in (16, 32, 64)}))
        for values in cases:
            for mode, addresses in ((16, (16, 32)), (32, (16, 32)), (64, (32, 64))):
                for address in addresses:
                    value = values[address]
                    for bits, suffix, reg in ((8, "b", "al"), (16, "w", "ax"),
                                              (32, "l", "eax"), (64, "q", "rax")):
                        if bits == 64 and mode != 64:
                            continue
                        for store in (False, True):
                            opcode = 0xa0 + (bits != 8) + 2 * store
                            identity, widths = offsets[opcode]
                            width = widths[str(address)]
                            if type(width) is not int or width != address:
                                raise ValueError(f"{identity}: incorrect width for EASZ {address}")
                            prefix = bytes([0x67]) if mode != address else b""
                            if (bits == 16 and mode != 16) or (bits == 32 and mode == 16):
                                prefix += bytes([0x66])
                            if bits == 64:
                                prefix += bytes([0x48])
                            expected = prefix + bytes([opcode]) + value.to_bytes(width // 8, "little")
                            operands = [hex(value), "%" + reg]
                            if store:
                                operands.reverse()
                            mnemonic = ("movabs" if mode == 64 else "mov") + suffix
                            override = f"addr{address} " if mode != address else ""
                            asm = f".text\n.code{mode}\n{override}{mnemonic} {','.join(operands)}\n"
                            obj.unlink(missing_ok=True)
                            raw.unlink(missing_ok=True)
                            subprocess.run(["as", "--64", "-o", obj, "-"], input=asm, text=True, check=True,
                                           timeout=TOOL_TIMEOUT_SECONDS)
                            if obj.is_symlink() or not obj.is_file() or obj.stat().st_nlink != 1:
                                raise ValueError(f"{identity}: as produced no fresh output")
                            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True,
                                           timeout=TOOL_TIMEOUT_SECONDS)
                            if raw.is_symlink() or not raw.is_file() or raw.stat().st_nlink != 1:
                                raise ValueError(f"{identity}: objcopy produced no fresh output")
                            # Read only a bounded prefix; malformed tool output may be huge.
                            with raw.open("rb") as output:
                                actual = output.read(len(expected) + 2)
                            if len(actual) == len(expected) + 2:
                                raise ValueError(f"{identity}: {asm.strip()} expected {expected.hex()}, "
                                                 f"actual prefix {actual.hex()} (at least {len(actual)} bytes)")
                            if actual != expected:
                                raise ValueError(f"{identity}: {asm.strip()} expected {expected.hex()}, "
                                                 f"actual {actual.hex() or '<empty>'}")
                            count += 1
    print(f"{count} assembler comparisons across {len(offsets)} MOV moffs forms")


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes())["forms"])
