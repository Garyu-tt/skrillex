# SPDX-License-Identifier: GPL-2.0-or-later
"""The integer subset of AArch64 the superoptimizer works on.

An instruction is a tuple (op, sf, rd, rn, rm, shift, amount, imm, cond).
Registers are 0..30, ZR, or None; sf is 64 or 32.  `rm` is None for an immediate
form.  NZCV is the pseudo register FLAGS.  Anything that does not parse is left
alone: the tools only ever rewrite what they can model."""
import re

ZR, FLAGS = 31, 32
OPS = ["mov", "movk", "add", "sub", "adds", "subs", "and", "orr", "eor", "bic", "ands",
       "ubfm", "sbfm", "bfm", "csel", "csinc"]
CODE = {name: i for i, name in enumerate(OPS)}
SHIFTS = ["lsl", "lsr", "asr", "ror"]
CONDS = ["eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le"]


def reg(text):
    if text in ("xzr", "wzr"):
        return ZR, 64 if text[0] == "x" else 32
    m = re.fullmatch(r"([xw])(\d+)", text)
    if not m or int(m.group(2)) > 30:
        raise ValueError(text)
    return int(m.group(2)), 64 if m.group(1) == "x" else 32


def num(text):
    if not text.startswith("#"):
        raise ValueError(text)
    return int(text[1:], 0)


def make(op, sf, rd, rn=None, rm=None, shift=0, amount=0, imm=0, cond=0):
    return (CODE[op], sf, rd, rn, rm, shift, amount, imm & (1 << 64) - 1, cond)


def _operand(sf, parts):
    """The last operand of an ALU instruction: register with shift, or immediate."""
    if parts[0].startswith("#"):
        value = num(parts[0])
        if len(parts) == 2:
            kind, by = parts[1].split()
            if kind != "lsl":
                raise ValueError(kind)
            value <<= num(by)
        return dict(rm=None, imm=value)
    rm, width = reg(parts[0])
    if width != sf:
        raise ValueError("extended operand")
    if len(parts) == 2:
        kind, by = parts[1].split()
        return dict(rm=rm, shift=SHIFTS.index(kind), amount=num(by))
    return dict(rm=rm)


def parse(text):
    """One line of objdump output (mnemonic, a space, operands) or None."""
    try:
        m, _, rest = text.partition(" ")
        a = [x.strip() for x in rest.split(",")] if rest else []
        if m == "mov":
            rd, sf = reg(a[0])
            if a[1].startswith("#"):
                return make("mov", sf, rd, imm=num(a[1]))
            return make("mov", sf, rd, rm=reg(a[1])[0])
        if m == "movk":
            rd, sf = reg(a[0])
            by = num(a[2].split()[1]) if len(a) == 3 else 0
            return make("movk", sf, rd, rn=rd, amount=by, imm=num(a[1]))
        if m in ("add", "sub", "adds", "subs", "and", "orr", "eor", "bic", "ands"):
            rd, sf = reg(a[0])
            return make(m, sf, rd, rn=reg(a[1])[0], **_operand(sf, a[2:]))
        if m in ("cmp", "cmn", "tst"):
            rn, sf = reg(a[0])
            op = {"cmp": "subs", "cmn": "adds", "tst": "ands"}[m]
            return make(op, sf, ZR, rn=rn, **_operand(sf, a[1:]))
        if m in ("lsl", "lsr", "asr"):
            rd, sf = reg(a[0])
            rn, by = reg(a[1])[0], num(a[2])
            if m == "lsl":
                return make("ubfm", sf, rd, rn=rn, amount=(sf - by) % sf, imm=sf - 1 - by)
            return make("ubfm" if m == "lsr" else "sbfm", sf, rd, rn=rn, amount=by, imm=sf - 1)
        if m in ("ubfx", "sbfx", "bfxil", "bfi", "ubfiz"):
            rd, sf = reg(a[0])
            rn, lsb, width = reg(a[1])[0], num(a[2]), num(a[3])
            op = {"ubfx": "ubfm", "ubfiz": "ubfm", "sbfx": "sbfm"}.get(m, "bfm")
            if m in ("bfi", "ubfiz"):
                return make(op, sf, rd, rn=rn, amount=(sf - lsb) % sf, imm=width - 1)
            return make(op, sf, rd, rn=rn, amount=lsb, imm=lsb + width - 1)
        if m in ("uxtb", "uxth", "sxtb", "sxth", "sxtw"):
            rd, sf = reg(a[0])
            width = {"b": 8, "h": 16, "w": 32}[m[-1]]
            op = "ubfm" if m[0] == "u" else "sbfm"
            return make(op, sf, rd, rn=reg(a[1])[0], amount=0, imm=width - 1)
        if m == "cset":
            rd, sf = reg(a[0])
            return make("csinc", sf, rd, rn=ZR, rm=ZR, cond=CONDS.index(a[1]) ^ 1)
        if m in ("csel", "csinc"):
            rd, sf = reg(a[0])
            return make(m, sf, rd, rn=reg(a[1])[0], rm=reg(a[2])[0], cond=CONDS.index(a[3]))
    except (ValueError, IndexError, KeyError):
        pass
    return None


def reads(ins):
    op, _, rd, rn, rm = ins[0], ins[1], ins[2], ins[3], ins[4]
    used = {r for r in (rn, rm) if r is not None and r != ZR}
    if op == CODE["bfm"] and rd != ZR:
        used.add(rd)
    if op in (CODE["csel"], CODE["csinc"]):
        used.add(FLAGS)
    return used


def writes(ins):
    out = set() if ins[2] == ZR else {ins[2]}
    if ins[0] in (CODE["adds"], CODE["subs"], CODE["ands"]):
        out.add(FLAGS)
    return out


def foreign(text):
    """(reads, writes) of a load or store that parse() does not model; (None,
    None) for anything else, where a liveness scan must stop."""
    m = text.split(" ", 1)[0]
    if not (m.startswith("ldr") or m.startswith("str") or m in ("ldp", "stp")):
        return None, None
    head, bracket, tail = text.partition("[")
    if not bracket or "]!" in tail or "]," in tail:
        return None, None
    registers = lambda s: {int(n) for n in re.findall(r"\b[xw](\d+)\b", s)}
    data, address = registers(head), registers(tail)
    if m[0] == "l":
        return address, data
    return address | data, set()


def canonical(code, live):
    """Rename registers in order of first use so that equal shapes are one key."""
    names = {}

    def name(r):
        if r is None or r == ZR:
            return r
        return names.setdefault(r, len(names))

    out = []
    for op, sf, rd, rn, rm, shift, amount, imm, cond in code:
        rn, rm = name(rn), name(rm)
        out.append((op, sf, name(rd), rn, rm, shift, amount, imm, cond))
    keep = tuple(sorted(FLAGS if r == FLAGS else names[r] for r in live))
    return (tuple(out), keep)


def show(ins):
    op, sf, rd, rn, rm, shift, amount, imm, cond = ins
    r = lambda n: ("x" if sf == 64 else "w") + ("zr" if n == ZR else str(n))
    name = OPS[op]
    if name == "mov":
        return f"mov {r(rd)}, " + (f"#{imm:#x}" if rm is None else r(rm))
    if name == "movk":
        return f"movk {r(rd)}, #{imm:#x}, lsl #{amount}"
    if name in ("ubfm", "sbfm", "bfm"):
        return f"{name} {r(rd)}, {r(rn)}, #{amount}, #{imm}"
    if name in ("csel", "csinc"):
        return f"{name} {r(rd)}, {r(rn)}, {r(rm)}, {CONDS[cond]}"
    last = f"#{imm:#x}" if rm is None else r(rm)
    if rm is not None and amount:
        last += f", {SHIFTS[shift]} #{amount}"
    return f"{name} {r(rd)}, {r(rn)}, {last}"


# Semantics, written once over an abstract machine so that the SMT proof and the
# concrete cross-check against real hardware use the same text.

def evaluate(code, registers, flags, bv):
    """registers: dict number -> value of 64 bits; flags: (n, z, c, v) of 1 bit.
    bv is the z3 module.  Returns the final (registers, flags)."""
    regs, n_, z_, c_, v_ = dict(registers), *flags
    for op, sf, rd, rn, rm, shift, amount, imm, cond in code:
        name = OPS[op]

        def get(r):
            if r == ZR:
                return bv.BitVecVal(0, sf)
            return regs[r] if sf == 64 else bv.Extract(31, 0, regs[r])

        def operand():
            if rm is None:
                return bv.BitVecVal(imm, sf)
            x = get(rm)
            if not amount:
                return x
            if shift == 0:
                return x << amount
            if shift == 1:
                return bv.LShR(x, amount)
            if shift == 2:
                return x >> amount
            return bv.RotateRight(x, amount)

        new_flags = None
        if name == "mov":
            value = operand()
        elif name == "movk":
            keep = bv.BitVecVal(~(0xffff << amount) & (1 << sf) - 1, sf)
            value = get(rn) & keep | bv.BitVecVal(imm << amount, sf)
        elif name in ("add", "adds", "sub", "subs"):
            x, y = get(rn), operand()
            carry = 0
            if name.startswith("sub"):
                y, carry = ~y, 1
            wide = bv.ZeroExt(1, x) + bv.ZeroExt(1, y) + bv.BitVecVal(carry, sf + 1)
            value = bv.Extract(sf - 1, 0, wide)
            if name.endswith("s"):
                sx, sy, sr = (bv.Extract(sf - 1, sf - 1, t) for t in (x, y, value))
                new_flags = (sr, _bit(bv, value == 0), bv.Extract(sf, sf, wide),
                             (~(sx ^ sy)) & (sx ^ sr))
        elif name in ("and", "ands", "orr", "eor", "bic"):
            x, y = get(rn), operand()
            value = {"and": x & y, "ands": x & y, "orr": x | y, "eor": x ^ y,
                     "bic": x & ~y}[name]
            if name == "ands":
                zero = bv.BitVecVal(0, 1)
                new_flags = (bv.Extract(sf - 1, sf - 1, value), _bit(bv, value == 0), zero, zero)
        elif name in ("ubfm", "sbfm", "bfm"):
            x = get(rn)
            r, s = amount, imm
            if s >= r:  # extract: bits s..r to the bottom
                width, lsb = s - r + 1, 0
                field = bv.Extract(s, r, x)
            else:  # insert: bits s..0 to position sf - r
                width, lsb = s + 1, sf - r
                field = bv.Extract(s, 0, x)
            if name == "bfm":
                old = get(rd)
                mask = bv.BitVecVal(((1 << width) - 1) << lsb, sf)
                placed = _zext(bv, field, sf - width) << lsb
                value = old & ~mask | placed
            else:
                extend = bv.SignExt if name == "sbfm" else bv.ZeroExt
                top = sf - width - lsb
                if top:
                    field = extend(top, field)
                value = field if not lsb else bv.Concat(field, bv.BitVecVal(0, lsb))
        else:
            zf = z_ == 1
            holds = [zf, c_ == 1, n_ == 1, v_ == 1, bv.And(c_ == 1, z_ == 0), n_ == v_,
                     bv.And(n_ == v_, z_ == 0)]
            base = {0: (0, False), 1: (0, True), 2: (1, False), 3: (1, True), 4: (2, False),
                    5: (2, True), 6: (3, False), 7: (3, True), 8: (4, False), 9: (4, True),
                    10: (5, False), 11: (5, True), 12: (6, False), 13: (6, True)}[cond]
            test = bv.Not(holds[base[0]]) if base[1] else holds[base[0]]
            other = get(rm) + 1 if name == "csinc" else get(rm)
            value = bv.If(test, get(rn), other)
        if new_flags:
            n_, z_, c_, v_ = new_flags
        if rd != ZR:
            regs[rd] = value if sf == 64 else bv.ZeroExt(32, value)
    return regs, (n_, z_, c_, v_)


def _zext(bv, x, by):
    return bv.ZeroExt(by, x) if by else x


def _bit(bv, condition):
    return bv.If(condition, bv.BitVecVal(1, 1), bv.BitVecVal(0, 1))
