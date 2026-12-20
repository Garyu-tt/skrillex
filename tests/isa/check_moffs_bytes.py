# SPDX-License-Identifier: GPL-3.0-or-later
"""Check every MOV moffs width/direction against actual GNU assembler output."""
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile

# Each small assembler comparison must have a finite tool budget.
TOOL_TIMEOUT_SECONDS = 10


def regular_single_link(metadata):
    return stat.S_ISREG(metadata.st_mode) and metadata.st_nlink == 1


def fresh_output(path):
    try:
        return regular_single_link(path.lstat())
    except FileNotFoundError:
        return False


def read_fresh_raw(path, limit, identity):
    """Bind the bounded comparison to the regular artifact actually opened."""
    try:
        before = path.lstat()
    except FileNotFoundError:
        raise ValueError(f"{identity}: objcopy produced no fresh output") from None
    if not regular_single_link(before):
        raise ValueError(f"{identity}: objcopy produced no fresh output")
    message = f"{identity}: raw output changed or could not be opened"
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0)
    if os.name == "posix":
        if not hasattr(os, "O_NOFOLLOW") or not hasattr(os, "O_NONBLOCK"):
            raise ValueError(f"{identity}: safe raw output open flags unavailable")
        flags |= os.O_NOFOLLOW | os.O_NONBLOCK

    def fingerprint(metadata):
        return (metadata.st_dev, metadata.st_ino, metadata.st_mode,
                metadata.st_nlink, metadata.st_uid, metadata.st_gid, metadata.st_size,
                metadata.st_mtime_ns, metadata.st_ctime_ns)

    try:
        fd = os.open(path, flags)
        primary = None
        try:
            opened = os.fstat(fd)
            if not regular_single_link(opened) or fingerprint(opened) != fingerprint(before):
                raise ValueError(message)
            data = bytearray()
            while len(data) < limit:
                chunk = os.read(fd, limit - len(data))
                if not chunk:
                    break
                data.extend(chunk)
            if (len(data) != min(opened.st_size, limit)
                    or fingerprint(os.fstat(fd)) != fingerprint(opened)
                    or fingerprint(path.lstat()) != fingerprint(before)):
                raise ValueError(message)
            return bytes(data)
        except BaseException as error:
            primary = error
            raise
        finally:
            try:
                os.close(fd)
            except OSError as cleanup:
                if primary is None:
                    raise
                primary.add_note(f"raw output descriptor cleanup failed: {cleanup}")
    except OSError as error:
        raise ValueError(message) from error


def check_data_operands(form, opcode):
    store = opcode in (0xa2, 0xa3)
    byte_operand = opcode in (0xa0, 0xa2)
    memory = ("MEM0", "MEM0", "w" if store else "r", "b" if byte_operand else "v")
    accumulator = ("REG0", "XED_REG_AL" if byte_operand else "OrAX()",
                   "r" if store else "w", "IMPL")
    expected = (memory, accumulator) if store else (accumulator, memory)
    if not form["operands"]:
        raise ValueError(f"{form['id']}: missing moffs operands")
    for layout in form["operands"]:
        primary = [item for item in layout["items"] if item["slot"] in ("MEM0", "REG0")]
        if len(primary) != 2 or any(
                (item["slot"], item["expression"], item["access"]) != spec[:3]
                or item["qualifiers"] != [spec[2], spec[3]]
                for item, spec in zip(primary, expected)):
            raise ValueError(f"{form['id']}: incorrect moffs data operands")


def verify(forms):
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
        for mode, addresses in ((16, (16, 32)), (32, (16, 32)), (64, (32, 64))):
            for address in addresses:
                value = {16: 0xa137, 32: 0x92345678, 64: 0x9182736455463728}[address]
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
                        if not fresh_output(obj):
                            raise ValueError(f"{identity}: as produced no fresh output")
                        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, raw], check=True,
                                       timeout=TOOL_TIMEOUT_SECONDS)
                        # Bind the bounded prefix to the checked artifact.
                        actual = read_fresh_raw(raw, len(expected) + 2, identity)
                        if len(actual) == len(expected) + 2:
                            raise ValueError(f"{identity}: {asm.strip()} expected {expected.hex()}, "
                                             f"actual prefix {actual.hex()} (at least {len(actual)} bytes)")
                        if actual != expected:
                            raise ValueError(f"{identity}: {asm.strip()} expected {expected.hex()}, "
                                             f"actual {actual.hex() or '<empty>'}")
                        count += 1
    print(f"{count} assembler comparisons across {len(offsets)} MOV moffs forms")


def unique_catalog_object(pairs):
    """Reject ambiguous decoded keys before any assembler invocation."""
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate catalog key: {key!r}")
        result[key] = value
    return result


def reject_catalog_constant(token):
    """Reject Python JSON extensions before starting any assembler."""
    raise ValueError(f"non-JSON catalog constant: {token}")


if __name__ == "__main__":
    # Generated XED catalogs are UTF-8 JSON, not autodetected binary encodings.
    verify(json.loads(Path(sys.argv[1]).read_bytes().decode("utf-8"),
                      object_pairs_hook=unique_catalog_object,
                      parse_constant=reject_catalog_constant)["forms"])
