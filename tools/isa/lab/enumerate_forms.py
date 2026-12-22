#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Enumerate x86-64 encoding forms independently of Skrillex.

Walks the legacy, VEX and EVEX opcode spaces and keeps every candidate that GNU
binutils decodes as a real instruction without stray prefixes. One row per
form: (encoding space, map, opcode, mandatory prefix, W, L, mnemonic, operand
signature). The hardware probe later confirms each row on a real CPU.
"""
import argparse, itertools, os, re, subprocess, sys, tempfile

SLOT = 24
IMM = bytes((0x0b, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x08))
LEGACY_PREFIX = {0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65, 0x66, 0x67, 0xf0, 0xf2, 0xf3, 0x0f,
                 0xc4, 0xc5, 0x62} | set(range(0x40, 0x50))
MAPS = {0: b"", 1: b"\x0f", 2: b"\x0f\x38", 3: b"\x0f\x3a"}
LOCKABLE = {"add", "or", "adc", "sbb", "and", "sub", "xor", "inc", "dec", "neg", "not", "xchg",
            "cmpxchg", "xadd", "bts", "btr", "btc", "cmpxchg8b", "cmpxchg16b"}

# All 64 register ModRM bytes (some select the instruction) plus one memory form per reg field.
MODRM = [(0xc0 | r << 3 | m) for r in range(8) for m in range(8)] + [(r << 3 | 3) for r in range(8)]
MODRM_VEC = [(0xc0 | r << 3 | m) for r in range(8) for m in (1, 2)] + [(r << 3 | 3) for r in range(8)]


def candidates():
    for mp, lead in MAPS.items():
        for op in range(256):
            if mp == 0 and op in LEGACY_PREFIX:
                continue
            if mp == 1 and op in (0x38, 0x3a):
                continue
            for pfx in (b"", b"\x66", b"\xf2", b"\xf3"):
                for w in (0, 1):
                    rex = b"\x48" if w else b""
                    for modrm in MODRM:
                        yield ("legacy", mp, op, pfx.hex(), w, 0, modrm,
                               pfx + rex + lead + bytes((op, modrm)) + IMM[:6])
    for mp in (1, 2, 3):
        for op in range(256):
            for pp in range(4):
                for w in (0, 1):
                    for ll in (0, 1):
                        # ~R ~X ~B set; vvvv names register 2 (stored inverted) or is unused.
                        for vvvv in (0b1101, 0b1111):
                            head = bytes((0xc4, 0xe0 | mp, w << 7 | vvvv << 3 | ll << 2 | pp, op))
                            for modrm in MODRM_VEC:
                                yield ("vex", mp, op, str(pp), w, ll, modrm,
                                       head + bytes((modrm,)) + IMM[:2])
    for mp in (1, 2, 3, 5, 6):
        for op in range(256):
            for pp in range(4):
                for w in (0, 1):
                    for ll in (0, 1, 2):
                        for vvvv in (0b1101, 0b1111):
                            head = bytes((0x62, 0xf0 | mp, w << 7 | vvvv << 3 | 0x4 | pp,
                                          ll << 5 | 0x08 | 0x1, op))  # aaa = k1
                            for modrm in MODRM_VEC:
                                yield ("evex", mp, op, str(pp), w, ll, modrm,
                                       head + bytes((modrm,)) + IMM[:2])


REG = [("r64", r"r(ax|bx|cx|dx|si|di|sp|bp|8|9|1[0-5])"),
       ("r32", r"e(ax|bx|cx|dx|si|di|sp|bp)|r(8|9|1[0-5])d"),
       ("r16", r"(ax|bx|cx|dx|si|di|sp|bp)|r(8|9|1[0-5])w"),
       ("r8", r"[abcd][lh]|(si|di|sp|bp)l|r(8|9|1[0-5])b"),
       ("xmm", r"xmm\d+"), ("ymm", r"ymm\d+"), ("zmm", r"zmm\d+"), ("mm", r"mm[0-7]"),
       ("st", r"st(\([0-7]\))?"), ("k", r"k[0-7]"), ("seg", r"[cdefgs]s"),
       ("cr", r"cr\d+"), ("dr", r"db\d+|dr\d+"), ("bnd", r"bnd[0-3]"), ("tmm", r"tmm\d")]
REG = [(n, re.compile(r"^(?:%s)$" % p)) for n, p in REG]
SIZES = {"BYTE": "m8", "WORD": "m16", "DWORD": "m32", "QWORD": "m64", "TBYTE": "m80",
         "XMMWORD": "m128", "YMMWORD": "m256", "ZMMWORD": "m512", "OWORD": "m128",
         "FWORD": "m48"}


def operand(text):
    text = re.sub(r"\{[^}]*\}", "", text).strip()
    if "[" in text or "PTR" in text or "BCST" in text or re.match(r"^[cdefgs]s:", text):
        head = text.split()[0] if text.split() else ""
        return SIZES.get(head, "m")
    for name, rx in REG:
        if rx.match(text):
            return name
    if re.match(r"^-?0x[0-9a-f]+$", text) or text.isdigit():
        return "imm"
    return "?" + text


STRAY = re.compile(r"^(data16|data32|addr32|addr16|rex(\.\w+)?|cs|ds|es|ss|fs|gs|\{.*)$")
STRING = re.compile(r"^(movs|cmps|stos|lods|scas|ins|outs)$")


def parse(text):
    """Return (lead_words, mnemonic, signature) or None."""
    if "(bad)" in text:
        return None
    text = text.split("#")[0].split("<")[0].strip()
    words = text.split()
    lead = []
    while words and words[0] in ("lock", "rep", "repz", "repnz", "bnd", "notrack",
                                 "xacquire", "xrelease"):
        lead.append(words.pop(0))
    if not words or STRAY.match(words[0]):
        return None
    mnem = words[0]
    ops = [operand(o) for o in " ".join(words[1:]).split(",") if o.strip()]
    if any(o.startswith("?") for o in ops):
        return None
    if any(w in ("bnd", "notrack", "xacquire", "xrelease") for w in lead):
        return None
    if "lock" in lead and mnem not in LOCKABLE:
        return None
    if any(w.startswith("rep") for w in lead) and not STRING.match(mnem) and mnem != "ret":
        return None
    return lead, mnem, ",".join(ops)


def disassemble(batch, work):
    blob = os.path.join(work, "slots.bin")
    with open(blob, "wb") as out:
        for item in batch:
            code = item[-1]
            out.write(code + b"\x90" * (SLOT - len(code)))
    proc = subprocess.Popen(["objdump", "-D", "-z", "-w", "-b", "binary", "-m", "i386:x86-64",
                             "-M", "intel", "--insn-width=16", blob],
                            stdout=subprocess.PIPE, text=True)
    found = {}
    for line in proc.stdout:
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        try:
            addr = int(parts[0].strip().rstrip(":"), 16)
        except ValueError:
            continue
        if addr % SLOT == 0:
            found[addr // SLOT] = (len(parts[1].split()), parts[2].strip())
    proc.wait()
    return found


# Addresses used by the lab: code at WITNESS_PC, the memory operand at TARGET.
WITNESS_PC, TARGET = 0x4a8045, 0x4ab000


def le32(v):
    return (v & 0xffffffff).to_bytes(4, "little")


def address_variants(encoded, at, w, locked):
    """Re-encode the [rbx] form with other addressing and register choices."""
    if at == 0 or at >= len(encoded):
        return
    modrm_at = at + 1  # one opcode byte after prefixes and map escape
    if modrm_at >= len(encoded):
        return
    modrm = encoded[modrm_at]
    start = 1 if locked else 0
    legacy = 0
    while encoded[start + legacy] in (0x66, 0xf2, 0xf3):
        legacy += 1
    head, rest = encoded[:start + legacy], encoded[start + legacy:]
    if w:
        rest = rest[1:]
    opcode = encoded[start + legacy + w:modrm_at]
    tail = encoded[modrm_at + 1:]
    rex = 0x45 | w << 3
    yield "ext", head + bytes((rex,)) + opcode + bytes((modrm,)) + tail
    if modrm >= 0xc0 or modrm & 0xc7 != 0x03:
        return
    reg = modrm & 0x38
    wide = bytes((0x48,)) if w else b""

    def build(mod_and_more, prefix=b"", rex_byte=wide):
        return head + prefix + rex_byte + opcode + mod_and_more + tail

    yield "sib", build(bytes((0x44 | reg, 0x8b, 0x10)))
    yield "sib-ext", build(bytes((0x44 | reg, 0x8b, 0x10)), rex_byte=bytes((0x47 | w << 3,)))
    yield "disp32", build(bytes((0x85 | reg,)) + le32(-0x200))
    yield "abs", build(bytes((0x04 | reg, 0x25)) + le32(TARGET))
    size = len(build(bytes((0x05 | reg, 0, 0, 0, 0))))
    yield "rip", build(bytes((0x05 | reg,)) + le32(TARGET - (WITNESS_PC + size)))
    yield "addr32", build(bytes((modrm,)), prefix=b"\x67")
    yield "gs", build(bytes((modrm,)), prefix=b"\x65")


def variants_of(forms, work):
    pending = []
    for key, (encoded, at) in sorted(forms.items()):
        space, mp, op, pfx, w, ll, name, sig = key
        if w and (space, mp, op, pfx, 0, ll, name, sig) in forms:
            continue
        for label, code in address_variants(encoded, at, w, name.startswith("lock ")):
            pending.append((key, label, code))
    # binutils prints an ignored prefix separately, so strip it before decoding.
    shown = []
    for key, label, code in pending:
        probe = code
        if label in ("addr32", "gs"):
            drop = 0x67 if label == "addr32" else 0x65
            where = probe.index(bytes((drop,)))
            probe = probe[:where] + probe[where + 1:]
            if label == "gs" and probe != code:
                pass
        shown.append((key, probe))
    found = disassemble(shown, work)
    rows = []
    for index, (key, label, code) in enumerate(pending):
        space, mp, op, pfx, w, ll, name, sig = key
        if index not in found or found[index][0] != len(shown[index][1]):
            continue
        parsed = parse(found[index][1])
        if not parsed or " ".join(parsed[0] + [parsed[1]]) != name:
            continue
        rows.append((space, mp, f"{op:02x}", pfx or "-", w, ll, name, sig or "-",
                     code.hex(), 0, label))
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--output", required=True)
    ap.add_argument("--space", default="legacy", choices=("legacy", "vex", "evex"))
    args = ap.parse_args()
    forms, total = {}, 0
    work = tempfile.mkdtemp(prefix="isa-enum-")
    stream = (c for c in candidates() if c[0] == args.space)
    while True:
        batch = list(itertools.islice(stream, 100000))
        if not batch:
            break
        total += len(batch)
        found = disassemble(batch, work)
        for index, (space, mp, op, pfx, w, ll, modrm, code) in enumerate(batch):
            if index not in found:
                continue
            length, text = found[index]
            if length > len(code) or (space == "legacy" and mp == 0 and op == 0x9b and length > 1):
                continue
            parsed = parse(text)
            if not parsed:
                continue
            lead, mnem, sig = parsed
            variants = [(lead, code[:length])]
            if space == "legacy" and pfx not in ("f2", "f3") and modrm < 0xc0 and mnem in LOCKABLE:
                variants.append((["lock"], b"\xf0" + code[:length]))
            for words, encoded in variants:
                name = " ".join(words + [mnem])
                at = len(words and words[0] == "lock" and b"x" or b"") + len(pfx) // 2 + w + len(MAPS[mp]) if space == "legacy" else 0
                forms.setdefault((space, mp, op, pfx, w, ll, name, sig), (encoded, at))
    # W=1 rows that decode exactly like W=0 only carry an ignored REX.W / VEX.W.
    rows, redundant = [], 0
    for key, (encoded, _) in sorted(forms.items()):
        space, mp, op, pfx, w, ll, name, sig = key
        ignored = w == 1 and (space, mp, op, pfx, 0, ll, name, sig) in forms
        redundant += ignored
        rows.append((space, mp, f"{op:02x}", pfx or "-", w, ll, name, sig or "-",
                     encoded.hex(), int(ignored), "base"))
    if args.space == "legacy":
        rows += variants_of(forms, work)
    with open(args.output, "w") as out:
        out.write("space\tmap\topcode\tprefix\tw\tl\tmnemonic\toperands\tbytes\tw_ignored\tvariant\n")
        for row in rows:
            out.write("\t".join(map(str, row)) + "\n")
    print(f"{args.space}: {len(rows)} rows ({redundant} W-ignored) from {total} candidates")


if __name__ == "__main__":
    main()
