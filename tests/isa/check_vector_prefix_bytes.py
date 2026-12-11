# SPDX-License-Identifier: GPL-3.0-or-later
"""Check ADD and lane insert/extract prefix metadata against GNU as VEX and EVEX bytes."""
import json
import math
import re
from pathlib import Path
import subprocess
import sys
import tempfile


def vectors():
    for family, marker in (("vex", "VV1"), ("evex", "EVV")):
        for name in ("vaddps", "vaddpd", "vaddss", "vaddsd"):
            packed = name in ("vaddps", "vaddpd")
            widths = ("xmm", "ymm", "zmm") if packed else ("xmm",)
            for register in widths:
                if family == "vex" and register == "zmm":
                    continue
                for memory in (False, True):
                    # Extended r/m operands require the three-byte VEX prefix.
                    for extended in ((False, True) if family == "vex" else (False,)):
                        source = ("(%r8)" if extended else "(%rax)") if memory else f"%{register}{10 if extended else 2}"
                        asm = f"{{{family}}} {name} {source}, %{register}1, %{register}0"
                        prefix = 0x62 if family == "evex" else (0xc4 if extended else 0xc5)
                        yield asm, marker, name.upper(), packed, memory, prefix, widths.index(register), 0x58, None

    # VEX.0F3A opcodes 16 and 22 distinguish dword/qword using only W.
    for op, opcode in (("vpextr", 0x16), ("vpinsr", 0x22)):
        for size, reg, expected_w in (("d", "%r9d", 0), ("q", "%r9", 1)):
            for memory in (False, True):
                operand = "(%r8)" if memory else reg
                args = f"%xmm1, {operand}" if op == "vpextr" else f"{operand}, %xmm1, %xmm0"
                name = op + size
                yield (f"{{vex}} {name} $1, {args}", "VV1", name.upper(),
                       False, memory, 0xc4, 0, opcode, expected_w)


def validate_modrm_domains(domains):
    # Python considers False == 0 and 1.0 == 1. Validate the actual JSON
    # domain representation before membership can turn those into evidence.
    if type(domains) is not dict:
        raise ValueError("invalid ModRM domains")
    for field, limit in (("MOD", 3), ("REG", 7), ("RM", 7)):
        values = domains.get(field)
        if type(values) is not list or any(type(v) is not int or not 0 <= v <= limit for v in values):
            raise ValueError(f"invalid ModRM domain for {field}")
    return None


def matches_modrm(domains, fields):
    validate_modrm_domains(domains)
    return all(value in domains[field] for field, value in fields.items())


def verify(forms):
    # IDs are printed as whitespace-separated evidence tokens. Validate the
    # full inventory before matching so even an unselected duplicate is refused.
    if type(forms) is not list:
        raise ValueError("invalid catalog forms container")
    identities = set()
    for form in forms:
        if type(form) is not dict:
            raise ValueError("invalid catalog form object")
        identity = form.get("id")
        if type(identity) is not str or not re.fullmatch(r"[A-Za-z0-9:_-]{1,128}", identity):
            raise ValueError("invalid catalog form ID")
        if identity in identities:
            raise ValueError("duplicate catalog form ID")
        identities.add(identity)
        # The importer emits raw.split(), never substring or mapping membership.
        if type(form.get("iclass")) is not str or not form["iclass"]:
            raise ValueError("invalid catalog iclass")
        patterns = form.get("patterns")
        if type(patterns) is not list:
            raise ValueError("invalid catalog patterns container")
        for pattern in patterns:
            if type(pattern) is not dict:
                raise ValueError("invalid catalog pattern object")
            tokens = pattern.get("tokens")
            if type(tokens) is not list or any(type(token) is not str or not token or
                                               any(c.isspace() for c in token) for token in tokens):
                raise ValueError("invalid catalog pattern tokens")
            if "VV1" in tokens and "EVV" in tokens:
                raise ValueError("conflicting vector prefix family")
            # Refuse malformed domains before assembly, even on unselected forms.
            # A null domain is valid when the source has no explicit ModR/M capture.
            if pattern.get("modrm_domains") is not None:
                validate_modrm_domains(pattern["modrm_domains"])
            if ("VV1" in tokens or "EVV" in tokens) and "modrm_domains" not in pattern:
                raise ValueError("missing ModRM domains")
    cases = list(vectors())
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        assembly = ".text\n" + "".join(asm + "\n.balign 16,0\n" for asm, *_ in cases)
        subprocess.run(["as", "--64", "-o", root / "oracle.o", "-"], input=assembly,
                       text=True, check=True, stdout=subprocess.DEVNULL)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", root / "oracle.o",
                        root / "oracle.bin"], check=True, stdout=subprocess.DEVNULL)
        blob = (root / "oracle.bin").read_bytes()
    if len(blob) != 16 * len(cases):
        raise ValueError("unexpected assembler case alignment")
    verified = []
    for index, (asm, marker, name, packed, memory, prefix, expected_vl, opcode, expected_w) in enumerate(cases):
        word = blob[16 * index:16 * (index + 1)]
        if word[0] != prefix:
            raise ValueError(f"{asm}: expected prefix {prefix:02x}, got {word[0]:02x}")
        if marker == "EVV" and word[0] == 0x62:
            # EVEX P0 bit 3 is reserved zero; P1 bit 2 is fixed one.
            if word[1] & 0x08 or not (word[2] & 0x04):
                raise ValueError(f"{asm}: invalid EVEX fixed bits")
            # These fixtures have no masking, zeroing, broadcast or rounding.
            if word[3] & 0x97:  # z, b and aaa
                raise ValueError(f"{asm}: unexpected EVEX modifiers")
            opcode_map = word[1] & 7
            w = word[2] >> 7
            pp, vl, opcode_index = word[2] & 3, (word[3] >> 5) & 3, 4
        elif marker == "VV1" and word[0] in (0xc4, 0xc5):
            opcode_index = 3 if word[0] == 0xc4 else 2
            opcode_map = word[1] & 31 if word[0] == 0xc4 else 1
            payload = word[opcode_index - 1]
            w = payload >> 7 if word[0] == 0xc4 else 0
            pp, vl = payload & 3, (payload >> 2) & 1
        else:
            raise ValueError(f"{asm}: unexpected prefix")
        expected_pp = {"VADDPS": 0, "VADDPD": 1, "VADDSS": 2, "VADDSD": 3,
                       "VPEXTRD": 1, "VPEXTRQ": 1, "VPINSRD": 1, "VPINSRQ": 1}[name]
        if pp != expected_pp:
            raise ValueError(f"{asm}: expected pp={expected_pp}, got {pp}")
        # EVEX ADD uses a mnemonic-specific W bit; VEX ADD is WIG.
        if marker == "EVV" and w != int(name in ("VADDPD", "VADDSD")):
            raise ValueError(f"{asm}: unexpected EVEX ADD W={w}")
        expected_map = 1 if expected_w is None else 3
        if opcode_map != expected_map:
            raise ValueError(f"{asm}: expected opcode map {expected_map}, got {opcode_map}")
        if expected_w is not None and w != expected_w:
            raise ValueError(f"{asm}: expected W={expected_w}, got {w}")
        modrm = word[opcode_index + 1]
        if word[opcode_index] != opcode or (modrm >> 6 != 3) != memory:
            raise ValueError(f"{asm}: unexpected opcode or operand")
        # Fixed operands specify exact low register fields and addressing mode,
        # not merely the register/memory class. Extension bits are separate.
        expected_modrm = ((0x08 if memory else 0xc9) if name.startswith("VPEXTR")
                          else (0x00 if memory else 0xc1) if name.startswith("VPINSR")
                          else (0x00 if memory else 0xc2))
        if modrm != expected_modrm:
            raise ValueError(f"{asm}: expected ModRM={expected_modrm:02x}, got {modrm:02x}")
        # Fixed operands use low destination and vvvv registers; C4 fixtures
        # always use an extended r/m operand, and no fixture uses an index.
        if prefix == 0x62:
            extensions_ok = (word[1] & 0xf0) == 0xf0 and bool(word[3] & 0x08)
            payload = word[2]
        elif prefix == 0xc4:
            extensions_ok = (word[1] & 0xe0) == 0xc0
            payload = word[2]
        else:
            extensions_ok = bool(word[1] & 0x80)
            payload = word[1]
        # VPEXTR reserves vvvv=1111; ADD and VPINSR encode inverted register 1.
        expected_vvvv = 0xf if name.startswith("VPEXTR") else 0xe
        if not extensions_ok or ((payload >> 3) & 0xf) != expected_vvvv:
            raise ValueError(f"{asm}: unexpected register extension or vvvv field")
        # Lane fixtures use register-direct or [r8] without SIB/displacement.
        if expected_w is not None and word[opcode_index + 2] != 1:
            raise ValueError(f"{asm}: unexpected lane immediate")
        # Each fixture is a single instruction followed by explicit zero padding.
        end = opcode_index + 2 + int(expected_w is not None)
        if any(word[end:]):
            raise ValueError(f"{asm}: unexpected nonzero bytes after instruction")
        # Select the expected source form independently of imported pp / VL.
        if vl != expected_vl:
            raise ValueError(f"{asm}: unexpected encoded vector length {vl}")
        suffix = ("VL128", "VL256", "VL512")[expected_vl]
        fields = {"MOD": modrm >> 6, "REG": (modrm >> 3) & 7, "RM": modrm & 7}
        rows = [(form["id"], p) for form in forms if form["iclass"] == name
                for p in form["patterns"] if marker in p["tokens"]
                and p["modrm_domains"] is not None
                and matches_modrm(p["modrm_domains"], fields)
                and (not packed or suffix in p["tokens"])
                and "not64" not in p["tokens"] and "BCRC=1" not in p["tokens"]]
        if not rows or any(p["explicit_xed_w"] not in (None, w) or p["encoded_pp"] != pp or
                           (expected_w is not None and p["explicit_xed_w"] != expected_w) or
                           (packed and p["explicit_xed_vl"] != vl) for _, p in rows):
            raise ValueError(f"{asm}: catalog selectors disagree with {word.hex()}")
        # Validate the normalized declaration even for scalar/LIG forms. Do not
        # equate unspecified or normalized XED length with physical L/L' bits.
        for _, pattern in rows:
            # JSON booleans and floats compare equal to Python integers.
            # Require the normalized selectors to retain their actual types.
            for field in ("explicit_xed_w", "encoded_pp", "explicit_xed_vl"):
                value = pattern[field]
                if type(value) is not int and (field == "encoded_pp" or value is not None):
                    raise ValueError(f"{asm}: invalid selector type for {field}")
            pp_aliases = {i for i, token in enumerate(("VNP", "V66", "VF3", "VF2"))
                          if token in pattern["tokens"]}
            if pp_aliases != {pattern["encoded_pp"]}:
                raise ValueError(f"{asm}: inconsistent explicit XED pp")
            w_aliases = {value for token, value in (("W0", 0), ("W1", 1),
                         ("norexw_prefix", 0), ("rexw_prefix", 1))
                         if token in pattern["tokens"]}
            if len(w_aliases) > 1 or pattern["explicit_xed_w"] != next(iter(w_aliases), None):
                raise ValueError(f"{asm}: inconsistent explicit XED W")
            declared = {i for i, token in enumerate(("VL128", "VL256", "VL512"))
                        if token in pattern["tokens"]}
            if len(declared) > 1 or pattern["explicit_xed_vl"] != next(iter(declared), None):
                raise ValueError(f"{asm}: inconsistent explicit XED vector length")
        verified.append((asm, *(identity for identity, _ in rows)))
    # Publish evidence only after every assembled case and catalog match passes.
    for row in verified:
        print(*row)


def unique_object(pairs):
    # Reject ambiguous JSON before the decoder can overwrite an earlier value.
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate catalog JSON key")
        result[key] = value
    return result


def reject_constant(value):
    raise ValueError("nonstandard catalog JSON constant")


def finite_float(value):
    number = float(value)
    if not math.isfinite(number):
        raise ValueError("nonfinite catalog JSON number")
    return number


if __name__ == "__main__":
    verify(json.loads(Path(sys.argv[1]).read_bytes().decode("utf-8"), object_pairs_hook=unique_object,
                      parse_constant=reject_constant, parse_float=finite_float)["forms"])
