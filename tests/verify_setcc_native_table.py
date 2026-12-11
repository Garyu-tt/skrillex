#!/usr/bin/env python3
"""Verify the portable SETcc truth table on a Linux x86-64 host.

Optional maintainer check: python3 tests/verify_setcc_native_table.py
Requires a native C compiler (CC, default cc). No target/Switch dependency.
"""
import os
import platform
import re
import shlex
import subprocess
import tempfile
from pathlib import Path


def main():
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        raise SystemExit("Requires Linux x86-64")
    source = Path(__file__).with_name("regression.c").read_text(encoding="utf-8")
    match = re.search(r"static const uint16_t truth\[32\]\s*=\s*\{([^}]+)\}", source)
    if not match:
        raise SystemExit("SETcc table not found")
    expected = [int(item.strip(), 0) for item in match[1].split(",") if item.strip()]
    if len(expected) != 32 or any(not 0 <= item <= 0xffff for item in expected):
        raise SystemExit("Invalid SETcc table")
    # System V ABI: RDI = requested flags, RSI = output buffer, RDX = flag snapshots.
    # No compiler-managed stack/red-zone access inside the assembly routine.
    assembly = ".text\n.globl native_setcc\n.type native_setcc,@function\nnative_setcc:\n"
    assembly += " pushfq\n popq %rax\n pushq %rdi\n popfq\n pushfq\n popq (%rdx)\n"
    # SETcc ignores ModR/M.reg. Encode mod=01, r/m=110 ([RSI+disp8])
    # explicitly to exercise every reg field, not just the assembler's /0.
    assembly += "".join(
        f" .byte 0x0f, {0x90 + cc}, {0x46 | (reg << 3)}, {16 * reg + cc}\n"
        f" pushfq\n popq {8 * (16 * reg + cc + 1)}(%rdx)\n"
        for reg in range(8) for cc in range(16)
    )
    assembly += " pushq %rax\n popfq\n ret\n.section .note.GNU-stack,\"\",@progbits\n"
    driver = r'''#include <stdio.h>
extern void native_setcc(unsigned long flags, unsigned char *out, unsigned long *snapshots);
int main(void) {
    const unsigned positions[] = {6, 7, 0, 11, 2, 4, 10};
    for (unsigned seed = 0; seed < 128; ++seed) {
        unsigned long flags = 0x202;
        for (unsigned i = 0; i < 7; ++i)
            flags |= (unsigned long)((seed >> i) & 1u) << positions[i];
        unsigned char out[128];
        for (unsigned i = 0; i < sizeof out; ++i) out[i] = 0xff;
        unsigned long snapshots[129];
        for (unsigned i = 0; i < 129; ++i) snapshots[i] = ~0ul;
        native_setcc(flags, out, snapshots);
        const unsigned long mask_flags = 0xcd5ul; /* ZF,SF,CF,OF,PF,AF,DF */
        for (unsigned i = 0; i < 129; ++i) {
            if ((snapshots[i] & mask_flags) != (flags & mask_flags)) {
                fprintf(stderr, "seed %u, snapshot %u: requested %lx, actual %lx\n",
                        seed, i, flags, snapshots[i]);
                return 1;
            }
        }
        for (unsigned reg = 0; reg < 8; ++reg) {
            unsigned mask = 0;
            for (unsigned i = 0; i < 16; ++i) {
                if (out[16 * reg + i] > 1) return 1;
                mask |= (unsigned)out[16 * reg + i] << i;
            }
            printf("%04x\n", mask);
        }
    }
    return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="skrillex-setcc-") as temp:
        root = Path(temp)
        (root / "native.S").write_text(assembly, encoding="utf-8")
        (root / "driver.c").write_text(driver, encoding="utf-8")
        exe = root / "oracle"
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
            str(root / "driver.c"), str(root / "native.S"), "-o", str(exe),
        ], check=True)
        actual = [int(line, 16) for line in subprocess.check_output([exe], text=True).splitlines()]
    if len(actual) != 128 * 8:
        raise SystemExit(f"Expected 1024 rows, got {len(actual)}")
    for index, mask in enumerate(actual):
        seed, reg = divmod(index, 8)
        if mask != expected[seed & 31]:
            raise SystemExit(f"seed {seed}, ModR/M.reg {reg}: native {mask:04x}, table {expected[seed & 31]:04x}")
    print("SETcc native table: 16384 predicates and 16512 flag snapshots PASS (128 flag combinations, 8 reg fields)")


if __name__ == "__main__":
    main()
