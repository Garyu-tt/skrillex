#!/usr/bin/env python3
"""Random straight-line integer sequences for the ISA lab.

Every instruction leaves at most AF undefined, so flags can flow from one
instruction into the next. RSP is never touched and RBX stays the data pointer.
"""
import argparse
import random

WIDTHS = (8, 16, 32, 64)


def modrm_register(reg, rm):
    return 0xC0 | (reg & 7) << 3 | (rm & 7)


def pick(rng, width, writable):
    """A register index; RSP never, RBX (and BH) never as a destination."""
    while True:
        r = rng.randrange(16)
        if r == 4 or (writable and r == 3):
            continue
        return r


def encode(rng, width, opcode, reg, rm, imm=b"", memory=False, escape=False):
    """REX + opcode + ModRM. memory: [rbx + disp8] instead of register rm."""
    rex = 0x40 | (8 if width == 64 else 0) | (4 if reg > 7 else 0) | (1 if rm > 7 and not memory else 0)
    # A bare REX keeps byte registers 4..7 meaning SPL.. instead of AH..; avoid both.
    need_rex = rex != 0x40 or (width == 8 and rng.random() < 0.5)
    out = bytearray()
    if width == 16:
        out.append(0x66)
    if need_rex:
        out.append(rex)
    if escape:
        out.append(0x0F)
    out.append(opcode)
    if memory:
        out += bytes((0x40 | (reg & 7) << 3 | 3, rng.randrange(0, 120, 8)))
    else:
        out.append(modrm_register(reg, rm))
    return bytes(out) + imm


def byte_safe(width, *registers):
    """Without a REX prefix 4..7 name AH CH DH BH; keep to 0..2 and 8..15."""
    return width != 8 or all(r < 3 or r > 7 for r in registers)


def registers(rng, width, first_written, second_written=False):
    while True:
        a = pick(rng, width, first_written)
        b = pick(rng, width, second_written)
        if byte_safe(width, a, b):
            return a, b


def immediate(rng, width, sign8):
    size = 1 if sign8 or width == 8 else 2 if width == 16 else 4
    edge = (0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF)
    value = rng.choice(edge) if rng.random() < 0.6 else rng.getrandbits(32)
    return (value & (1 << 8 * size) - 1).to_bytes(size, "little")


def instruction(rng):
    width = rng.choice(WIDTHS)
    byte = width == 8
    memory = rng.random() < 0.18
    kind = rng.randrange(16)
    if kind < 4:  # ALU reg, r/m: add or adc sbb and sub xor cmp
        base = rng.randrange(8) * 8
        reg, rm = registers(rng, width, base != 0x38)
        return encode(rng, width, base + (2 if byte else 3), reg, rm, memory=memory)
    if kind == 4:  # ALU r/m, reg
        base = rng.randrange(8) * 8
        rm, reg = registers(rng, width, base != 0x38 and not memory)
        return encode(rng, width, base + (0 if byte else 1), reg, rm, memory=memory)
    if kind == 5:  # ALU r/m, imm
        group = rng.randrange(8)
        rm, _ = registers(rng, width, group != 7 and not memory)
        sign8 = not byte and rng.random() < 0.5
        opcode = 0x80 if byte else 0x83 if sign8 else 0x81
        return encode(rng, width, opcode, group, rm, immediate(rng, width, sign8), memory)
    if kind == 6:  # inc dec
        rm, _ = registers(rng, width, not memory)
        return encode(rng, width, 0xFE if byte else 0xFF, rng.randrange(2), rm, memory=memory)
    if kind == 7:  # not neg
        rm, _ = registers(rng, width, not memory)
        return encode(rng, width, 0xF6 if byte else 0xF7, rng.choice((2, 3)), rm, memory=memory)
    if kind == 8:  # mov both directions
        store = rng.random() < 0.5
        reg, rm = registers(rng, width, not store, store and not memory)
        opcode = (0x88 if store else 0x8A) + (0 if byte else 1)
        return encode(rng, width, opcode, reg, rm, memory=memory)
    if kind == 9:  # shl shr sar rol ror rcl rcr by one
        group = rng.choice((0, 1, 2, 3, 4, 5, 7))
        rm, _ = registers(rng, width, not memory)
        return encode(rng, width, 0xD0 if byte else 0xD1, group, rm, memory=memory)
    if kind == 10:  # setcc
        rm, _ = registers(rng, 8, True)
        return encode(rng, 8, 0x90 + rng.randrange(16), 0, rm, escape=True)
    if kind == 11:  # cmovcc
        width = rng.choice((16, 32, 64))
        reg, rm = registers(rng, width, True)
        return encode(rng, width, 0x40 + rng.randrange(16), reg, rm, memory=memory, escape=True)
    if kind == 12:  # xchg xadd cmpxchg, register operands
        rm, reg = registers(rng, width, True, True)
        choice = rng.randrange(3)
        if choice == 0:
            return encode(rng, width, 0x86 if byte else 0x87, reg, rm)
        base = 0xC0 if choice == 1 else 0xB0
        return encode(rng, width, base + (0 if byte else 1), reg, rm, escape=True)
    if kind == 13:  # stc clc cmc
        return bytes((rng.choice((0xF5, 0xF8, 0xF9)),))
    if kind == 14:  # movzx movsx
        source = rng.choice((8, 16))
        width = rng.choice((32, 64))
        reg, rm = registers(rng, source, True)
        opcode = rng.choice((0xB6, 0xBE)) + (source == 16)
        return encode(rng, width, opcode, reg, rm, memory=memory, escape=True)
    width = rng.choice((32, 64))  # lea, bswap
    reg, rm = registers(rng, width, True)
    if rng.random() < 0.5:
        return encode(rng, width, 0x8D, reg, rm, memory=True)
    rex = 0x40 | (8 if width == 64 else 0) | (1 if reg > 7 else 0)
    return (bytes((rex,)) if rex != 0x40 else b"") + bytes((0x0F, 0xC8 + (reg & 7)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--count", type=int, default=4000)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    with open(args.output, "w") as out:
        out.write("space\tmap\topcode\tprefix\tw\tl\tmnemonic\toperands\tbytes\tw_ignored\tvariant\n")
        for i in range(args.count):
            steps = rng.randrange(2, 13)
            code = b"".join(instruction(rng) for _ in range(steps))
            if len(code) > 96:
                continue
            out.write("legacy\t0\t00\t-\t0\t0\tseq\tn%d\t%s\t0\tseq%d\n" % (i, code.hex(), steps))


if __name__ == "__main__":
    main()
